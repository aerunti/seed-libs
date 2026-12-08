/* http_tls_client.c — OpenSSL client for the Seed HTTPS servers.
 *
 * Mode "server": drives http_tls_server_test.sd through its fixed accept
 * sequence (bad TLS, plaintext, mismatched key, three-request session,
 * malformed chunk, slow header, slow body, bounded body, fragmented
 * 1 MiB, idle keep-alive and the two-worker pool). Mode "generic": one
 * authenticated POST against https_generic_server_test.sd.
 *
 *   http_tls_client server PORT CA
 *   http_tls_client generic PORT CA
 *
 * Exits 0 on success and prints nothing; errors go to stderr.
 */
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <ctype.h>
#include <netdb.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>

#include <openssl/err.h>
#include <openssl/ssl.h>
#include <openssl/x509v3.h>

static SSL_CTX *g_ctx;

static void die(const char *msg) {
  fprintf(stderr, "%s\n", msg);
  ERR_print_errors_fp(stderr);
  exit(1);
}

static int tcp_connect(int port) {
  int fd = socket(AF_INET, SOCK_STREAM, 0);
  if (fd < 0) die("socket");
  struct sockaddr_in addr;
  memset(&addr, 0, sizeof addr);
  addr.sin_family = AF_INET;
  addr.sin_port = htons((unsigned short)port);
  addr.sin_addr.s_addr = htonl(0x7f000001u);
  if (connect(fd, (struct sockaddr *)&addr, sizeof addr) < 0) {
    close(fd);
    return -1;
  }
  struct timeval tv = {4, 0};
  setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
  setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
  return fd;
}

/* The Seed server binds just after exec; retry briefly so the gate does not
 * race the listener. */
static int tcp_connect_retry(int port) {
  for (int i = 0; i < 100; i++) {
    int fd = tcp_connect(port);
    if (fd >= 0) return fd;
    usleep(50000);
  }
  return -1;
}

static SSL *tls_connect(int port, int *out_fd) {
  int fd = tcp_connect(port);
  if (fd < 0) return NULL;
  SSL *ssl = SSL_new(g_ctx);
  if (ssl == NULL) { close(fd); return NULL; }
  SSL_set_fd(ssl, fd);
  SSL_set_tlsext_host_name(ssl, "localhost");
  if (SSL_connect(ssl) != 1) {
    ERR_clear_error();
    SSL_free(ssl);
    close(fd);
    return NULL;
  }
  *out_fd = fd;
  return ssl;
}

static int ssl_send(SSL *ssl, const char *data, size_t len) {
  size_t sent = 0;
  while (sent < len) {
    int n = SSL_write(ssl, data + sent, (int)(len - sent));
    if (n <= 0) return -1;
    sent += (size_t)n;
  }
  return 0;
}

struct resp {
  int status;
  int version;        /* 10 or 11 */
  char conn[32];
  char body[64];
  int body_len;
};

/* Reads one response; requires Content-Length (the Seed server sends it
 * on every response this client checks). */
static int read_response(SSL *ssl, struct resp *r) {
  char buf[8192];
  size_t have = 0;
  buf[0] = 0;
  while (strstr(buf, "\r\n\r\n") == NULL) {
    if (have >= sizeof buf - 1) return -1;
    int n = SSL_read(ssl, buf + have, (int)(sizeof buf - 1 - have));
    if (n <= 0) return -1;
    have += (size_t)n;
    buf[have] = 0;
  }
  char *end = strstr(buf, "\r\n\r\n");
  int head_len = (int)(end - buf) + 4;
  memset(r, 0, sizeof *r);
  if (sscanf(buf, "HTTP/1.%d %d", &r->version, &r->status) != 2) return -1;
  r->version = r->version == 0 ? 10 : 11;
  const char *cl = strcasestr(buf, "Content-Length:");
  long want = 0;
  if (cl != NULL) want = strtol(cl + 15, NULL, 10);
  const char *cn = strcasestr(buf, "Connection:");
  if (cn != NULL) {
    cn += 11;
    while (*cn == ' ') cn++;
    size_t n = 0;
    while (cn[n] != 0 && cn[n] != '\r' && n < sizeof r->conn - 1) {
      r->conn[n] = (char)tolower((unsigned char)cn[n]);
      n++;
    }
    r->conn[n] = 0;
  }
  long got = (long)(have - (size_t)head_len);
  if (got > want) got = want;
  memcpy(r->body, buf + head_len, (size_t)got);
  while (got < want) {
    if (got >= (long)sizeof r->body - 1) return -1;
    int n = SSL_read(ssl, buf, (int)sizeof buf);
    if (n <= 0) return -1;
    long take = n;
    if (got + take > want) take = want - got;
    memcpy(r->body + got, buf, (size_t)take);
    got += take;
  }
  r->body_len = (int)got;
  r->body[got] = 0;
  return 0;
}

static int status_ok_contains(struct resp *r, const char *needle) {
  return r->status == 200 && strstr(r->body, needle) != NULL;
}

static void linger_reset(SSL *ssl, int fd) {
  struct linger lin;
  lin.l_onoff = 1;
  lin.l_linger = 0;
  setsockopt(fd, SOL_SOCKET, SO_LINGER, &lin, sizeof lin);
  SSL_free(ssl);
  close(fd);
}

struct third {
  int port;
  SSL *ssl;
  int fd;
  volatile int done;
};

static void *third_connect(void *arg) {
  struct third *t = (struct third *)arg;
  t->ssl = tls_connect(t->port, &t->fd);
  t->done = 1;
  return NULL;
}

static int run_server_mode(int port) {
  int fd = -1;
  /* 1. incomplete TLS record, then RST */
  fd = tcp_connect_retry(port);
  if (fd < 0) die("server: connect 1");
  const char garbage[] = "\x16\x03\x03\x00\x80\x01\x00\x00\x7c\x03\x03";
  send(fd, garbage, sizeof garbage - 1, 0);
  usleep(100000);
  struct linger lin = {1, 0};
  setsockopt(fd, SOL_SOCKET, SO_LINGER, &lin, sizeof lin);
  close(fd);

  /* 2. plaintext */
  fd = tcp_connect(port);
  if (fd < 0) die("server: connect 2");
  send(fd, "not a TLS ClientHello\r\n", strlen("not a TLS ClientHello\r\n"), 0);
  close(fd);

  /* 3. mismatched key: handshake must fail */
  int tfd = -1;
  SSL *ssl = tls_connect(port, &tfd);
  if (ssl != NULL) die("server: accepted a mismatched private key");
  ERR_clear_error();

  /* 4. three-request session: 1.0 keep-alive, 1.1 keep-alive, 1.0 close */
  ssl = tls_connect(port, &tfd);
  if (ssl == NULL) die("server: connect 4");
  const char *reqs[3] = {
      "GET /health HTTP/1.0\r\nHost: localhost\r\nConnection: keep-alive\r\n\r\n",
      "GET /health HTTP/1.1\r\nHost: localhost\r\nConnection: keep-alive\r\n\r\n",
      "GET /health HTTP/1.0\r\nHost: localhost\r\nConnection: close\r\n\r\n"};
  int versions[3] = {10, 11, 10};
  for (int i = 0; i < 3; i++) {
    if (ssl_send(ssl, reqs[i], strlen(reqs[i])) != 0) die("server: send 4");
    struct resp r;
    if (read_response(ssl, &r) != 0) die("server: read 4");
    if (r.status != 200 || strcmp(r.body, "ready") != 0 || r.version != versions[i])
      die("server: unexpected response 4");
  }
  SSL_shutdown(ssl);
  SSL_free(ssl);
  close(tfd);

  /* 5. malformed chunk */
  ssl = tls_connect(port, &tfd);
  if (ssl == NULL) die("server: connect 5");
  const char bad_chunk[] =
      "POST /health HTTP/1.1\r\nHost: localhost\r\nTransfer-Encoding: chunked\r\nConnection: close\r\n\r\nZ\r\n";
  ssl_send(ssl, bad_chunk, sizeof bad_chunk - 1);
  {
    struct resp r;
    if (read_response(ssl, &r) != 0 || r.status != 400)
      die("server: malformed chunk not rejected");
  }
  SSL_free(ssl);
  close(tfd);

  /* 6. slow header -> 408 */
  ssl = tls_connect(port, &tfd);
  if (ssl == NULL) die("server: connect 6");
  ssl_send(ssl, "GET /health HTTP/1.1\r\n", strlen("GET /health HTTP/1.1\r\n"));
  usleep(200000);
  ssl_send(ssl, "Host: localhost\r\n", strlen("Host: localhost\r\n"));
  usleep(200000);
  ssl_send(ssl, "X-Slow: one\r\n", strlen("X-Slow: one\r\n"));
  {
    struct resp r;
    if (read_response(ssl, &r) != 0 || r.status != 408)
      die("server: slow header not bounded");
  }
  SSL_free(ssl);
  close(tfd);

  /* 7. slow body -> 408 */
  ssl = tls_connect(port, &tfd);
  if (ssl == NULL) die("server: connect 7");
  ssl_send(ssl,
           "POST /health HTTP/1.1\r\nHost: localhost\r\nContent-Length: 65536\r\nConnection: close\r\n\r\n",
           strlen("POST /health HTTP/1.1\r\nHost: localhost\r\nContent-Length: 65536\r\nConnection: close\r\n\r\n"));
  usleep(250000);
  ssl_send(ssl, "ab", 2);
  usleep(250000);
  ssl_send(ssl, "cd", 2);
  {
    struct resp r;
    if (read_response(ssl, &r) != 0 || r.status != 408)
      die("server: slow body not bounded");
  }
  SSL_free(ssl);
  close(tfd);

  /* 8. body limit -> 400 "HTTP body exceeds limit" */
  ssl = tls_connect(port, &tfd);
  if (ssl == NULL) die("server: connect 8");
  ssl_send(ssl,
           "POST /health HTTP/1.1\r\nHost: localhost\r\nContent-Length: 100\r\nConnection: close\r\n\r\n",
           strlen("POST /health HTTP/1.1\r\nHost: localhost\r\nContent-Length: 100\r\nConnection: close\r\n\r\n"));
  {
    struct resp r;
    if (read_response(ssl, &r) != 0 || r.status != 400 ||
        strstr(r.body, "HTTP body exceeds limit") == NULL)
      die("server: body limit not enforced");
  }
  SSL_free(ssl);
  close(tfd);

  /* 9. fragmented 1 MiB -> 405 */
  ssl = tls_connect(port, &tfd);
  if (ssl == NULL) die("server: connect 9");
  {
    static char big[1048576];
    memset(big, 'x', sizeof big);
    char head[160];
    int hn = snprintf(head, sizeof head,
                      "POST /health HTTP/1.1\r\nHost: localhost\r\nContent-Length: 1048576\r\nConnection: close\r\n\r\n");
    ssl_send(ssl, head, (size_t)hn);
    ssl_send(ssl, big, 8192);
    usleep(50000);
    ssl_send(ssl, big + 8192, sizeof big - 8192);
    struct resp r;
    if (read_response(ssl, &r) != 0 || r.status != 405)
      die("server: fragmented 1 MiB body not read");
  }
  SSL_free(ssl);
  close(tfd);

  /* 10. idle keep-alive: 200 then 408 */
  ssl = tls_connect(port, &tfd);
  if (ssl == NULL) die("server: connect 10");
  ssl_send(ssl,
           "GET /health HTTP/1.1\r\nHost: localhost\r\nConnection: keep-alive\r\n\r\n",
           strlen("GET /health HTTP/1.1\r\nHost: localhost\r\nConnection: keep-alive\r\n\r\n"));
  {
    struct resp r;
    if (read_response(ssl, &r) != 0 || !status_ok_contains(&r, "ready") ||
        strcmp(r.conn, "keep-alive") != 0)
      die("server: idle keep-alive did not start");
    if (read_response(ssl, &r) != 0 || r.status != 408)
      die("server: idle keep-alive did not expire");
  }
  SSL_free(ssl);
  close(tfd);

  /* Pool: plaintext handshake failure, reset client, two stalled workers,
   * a third connect queued until a worker frees, resume and limits. */
  fd = tcp_connect(port);
  if (fd < 0) die("server: pool connect 1");
  send(fd, "GET /health HTTP/1.1\r\nHost: localhost\r\n\r\n",
       strlen("GET /health HTTP/1.1\r\nHost: localhost\r\n\r\n"), 0);
  close(fd);

  ssl = tls_connect(port, &tfd);
  if (ssl == NULL) die("server: pool connect 2");
  ssl_send(ssl, "GET /health HTTP/1.1\r\nHost:",
           strlen("GET /health HTTP/1.1\r\nHost:"));
  linger_reset(ssl, tfd);
  usleep(100000);

  SSL *stalled[2];
  int stalled_fd[2];
  for (int i = 0; i < 2; i++) {
    stalled[i] = tls_connect(port, &stalled_fd[i]);
    if (stalled[i] == NULL) die("server: stalled connect");
    ssl_send(stalled[i], "GET /health HTTP/1.1\r\nHost: ",
             strlen("GET /health HTTP/1.1\r\nHost: "));
  }
  usleep(200000);

  struct third t;
  memset(&t, 0, sizeof t);
  t.port = port;
  pthread_t th;
  pthread_create(&th, NULL, third_connect, &t);
  usleep(250000);
  if (t.done) die("server: pool accepted beyond its worker limit");

  ssl_send(stalled[0], "localhost\r\nConnection: close\r\n\r\n",
           strlen("localhost\r\nConnection: close\r\n\r\n"));
  {
    struct resp r;
    if (read_response(stalled[0], &r) != 0 || !status_ok_contains(&r, "ready"))
      die("server: older worker response");
  }
  SSL_free(stalled[0]);
  close(stalled_fd[0]);

  pthread_join(th, NULL);
  if (!t.done || t.ssl == NULL) die("server: pool blocked on the newest worker");
  {
    struct resp r;
    ssl_send(t.ssl,
             "GET /health HTTP/1.1\r\nHost: localhost\r\nConnection: keep-alive\r\n\r\n",
             strlen("GET /health HTTP/1.1\r\nHost: localhost\r\nConnection: keep-alive\r\n\r\n"));
    if (read_response(t.ssl, &r) != 0 || !status_ok_contains(&r, "ready") ||
        strcmp(r.conn, "keep-alive") != 0)
      die("server: resumed worker response");
    ssl_send(t.ssl,
             "GET /health HTTP/1.1\r\nHost: localhost\r\nConnection: keep-alive\r\n\r\n",
             strlen("GET /health HTTP/1.1\r\nHost: localhost\r\nConnection: keep-alive\r\n\r\n"));
    if (read_response(t.ssl, &r) != 0 || !status_ok_contains(&r, "ready") ||
        strcmp(r.conn, "close") != 0)
      die("server: worker request limit");
  }
  SSL_free(t.ssl);
  close(t.fd);

  ssl = tls_connect(port, &tfd);
  if (ssl == NULL) die("server: pool oversized connect");
  ssl_send(ssl,
           "POST /health HTTP/1.1\r\nHost: localhost\r\nContent-Length: 100\r\nConnection: close\r\n\r\n",
           strlen("POST /health HTTP/1.1\r\nHost: localhost\r\nContent-Length: 100\r\nConnection: close\r\n\r\n"));
  {
    struct resp r;
    if (read_response(ssl, &r) != 0 || r.status != 400 ||
        strstr(r.body, "HTTP body exceeds limit") == NULL)
      die("server: pool body limit");
  }
  SSL_free(ssl);
  close(tfd);

  {
    struct resp r;
    if (read_response(stalled[1], &r) != 0 || r.status != 408)
      die("server: pool request deadline");
  }
  SSL_free(stalled[1]);
  close(stalled_fd[1]);
  return 0;
}

static int run_generic_mode(int port) {
  int fd = -1;
  SSL *ssl = NULL;
  for (int attempt = 0; attempt < 50 && ssl == NULL; attempt++) {
    ssl = tls_connect(port, &fd);
    if (ssl == NULL) usleep(50000);
  }
  if (ssl == NULL) die("generic: cannot connect");
  const char body[] = "{\"operation_id\":\"op-https\",\"payload\":{\"id\":1}}";
  char req[1024];
  int n = snprintf(req, sizeof req,
                   "POST /echo HTTP/1.1\r\nHost: localhost\r\nAuthorization: Bearer seed-test\r\nContent-Type: application/json\r\nIdempotency-Key: https-conn\r\nContent-Length: %zu\r\nConnection: close\r\n\r\n%s",
                   strlen(body), body);
  if (ssl_send(ssl, req, (size_t)n) != 0) die("generic: send");
  struct resp r;
  if (read_response(ssl, &r) != 0) die("generic: read");
  if (r.status != 200 || strstr(r.body, "\"authorized\":true") == NULL ||
      strstr(r.body, "\"server\":\"seed\"") == NULL)
    die("generic: unexpected response");
  SSL_free(ssl);
  close(fd);
  return 0;
}

int main(int argc, char **argv) {
  if (argc != 4) {
    fprintf(stderr, "usage: http_tls_client server|generic PORT CA\n");
    return 2;
  }
  int port = atoi(argv[2]);
  const char *ca = argv[3];
  SSL_library_init();
  SSL_load_error_strings();
  g_ctx = SSL_CTX_new(TLS_client_method());
  if (g_ctx == NULL) die("client ctx");
  SSL_CTX_set_verify(g_ctx, SSL_VERIFY_PEER, NULL);
  if (SSL_CTX_load_verify_locations(g_ctx, ca, NULL) != 1) die("load CA");
  X509_VERIFY_PARAM *param = SSL_CTX_get0_param(g_ctx);
  X509_VERIFY_PARAM_set1_host(param, "localhost", 0);
  if (strcmp(argv[1], "server") == 0) {
    run_server_mode(port);
  } else if (strcmp(argv[1], "generic") == 0) {
    run_generic_mode(port);
  } else {
    fprintf(stderr, "unknown mode\n");
    return 2;
  }
  return 0;
}
