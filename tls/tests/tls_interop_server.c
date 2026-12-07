/* tls_interop_server.c — four OpenSSL peers for the TLS interop gate.
 *
 * Serves the same certificates as tls_interop.sh: an RSA leaf that
 * accepts TLS 1.2 and 1.3, one frozen at 1.2, an ECDSA P-384 leaf at
 * 1.3 and a three-deep chain at 1.3. Each listener answers /ok,
 * /second and 404 exactly like the Python http.server fixture.
 *
 *   tls_interop_server P1 P2 P3 P4 CERTDIR READY
 *
 * CERTDIR holds server.pem/server.key, ec-server.pem/ec-server.key and
 * deep-chain.pem/deep-server.key.
 */
#include <arpa/inet.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>

#include <openssl/err.h>
#include <openssl/ssl.h>

static int send_all(SSL *ssl, const char *data, size_t len) {
  size_t sent = 0;
  while (sent < len) {
    int n = SSL_write(ssl, data + sent, (int)(len - sent));
    if (n <= 0) return -1;
    sent += (size_t)n;
  }
  return 0;
}

static void handle(int fd, SSL_CTX *ctx) {
  SSL *ssl = SSL_new(ctx);
  if (ssl == NULL) { close(fd); return; }
  SSL_set_fd(ssl, fd);
  if (SSL_accept(ssl) != 1) {
    ERR_clear_error();
    SSL_free(ssl);
    close(fd);
    return;
  }
  char req[4096];
  size_t have = 0;
  int done = 0;
  while (!done && have < sizeof req - 1) {
    int n = SSL_read(ssl, req + have, (int)(sizeof req - 1 - have));
    if (n <= 0) break;
    have += (size_t)n;
    req[have] = 0;
    if (strstr(req, "\r\n\r\n") != NULL) done = 1;
  }
  req[have] = 0;
  char path[512];
  path[0] = 0;
  char *sp1 = strchr(req, ' ');
  if (sp1 != NULL) {
    char *sp2 = strchr(sp1 + 1, ' ');
    if (sp2 != NULL) {
      size_t n = (size_t)(sp2 - (sp1 + 1));
      if (n >= sizeof path) n = sizeof path - 1;
      memcpy(path, sp1 + 1, n);
      path[n] = 0;
    }
  }
  const char *body = "not found";
  const char *status = "404 Not Found";
  if (strcmp(path, "/ok") == 0) {
    body = "tls interop ok";
    status = "200 OK";
  } else if (strcmp(path, "/second") == 0) {
    body = "second response";
    status = "200 OK";
  }
  char resp[1024];
  int at = snprintf(resp, sizeof resp,
                    "HTTP/1.1 %s\r\nContent-Length: %zu\r\nConnection: close\r\n\r\n%s",
                    status, strlen(body), body);
  if (at > 0) send_all(ssl, resp, (size_t)at);
  SSL_shutdown(ssl);
  SSL_free(ssl);
  close(fd);
}

struct listener {
  int fd;
  SSL_CTX *ctx;
};

struct conn {
  int fd;
  SSL_CTX *ctx;
};

static void *handle_thread(void *arg) {
  struct conn *c = (struct conn *)arg;
  handle(c->fd, c->ctx);
  free(c);
  return NULL;
}

static void *serve(void *arg) {
  struct listener *l = (struct listener *)arg;
  for (;;) {
    int c = accept(l->fd, NULL, NULL);
    if (c < 0) continue;
    struct conn *job = (struct conn *)malloc(sizeof *job);
    if (job == NULL) { close(c); continue; }
    job->fd = c;
    job->ctx = l->ctx;
    pthread_t th;
    if (pthread_create(&th, NULL, handle_thread, job) == 0) {
      pthread_detach(th);
    } else {
      free(job);
      close(c);
    }
  }
  return NULL;
}

static SSL_CTX *make_ctx(const char *certdir, const char *chain,
                         const char *keyfile, int min_ver, int max_ver) {
  SSL_CTX *ctx = SSL_CTX_new(TLS_server_method());
  if (ctx == NULL) { ERR_print_errors_fp(stderr); exit(1); }
  SSL_CTX_set_min_proto_version(ctx, min_ver);
  SSL_CTX_set_max_proto_version(ctx, max_ver);
  char path[4096];
  snprintf(path, sizeof path, "%s/%s", certdir, chain);
  if (SSL_CTX_use_certificate_chain_file(ctx, path) != 1) {
    fprintf(stderr, "certificate chain failed: %s\n", path);
    ERR_print_errors_fp(stderr);
    exit(1);
  }
  snprintf(path, sizeof path, "%s/%s", certdir, keyfile);
  if (SSL_CTX_use_PrivateKey_file(ctx, path, SSL_FILETYPE_PEM) != 1) {
    fprintf(stderr, "private key failed: %s\n", path);
    ERR_print_errors_fp(stderr);
    exit(1);
  }
  return ctx;
}

static int listen_on(int port) {
  int fd = socket(AF_INET, SOCK_STREAM, 0);
  if (fd < 0) { perror("socket"); exit(1); }
  int one = 1;
  setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
  struct sockaddr_in addr;
  memset(&addr, 0, sizeof addr);
  addr.sin_family = AF_INET;
  addr.sin_port = htons((unsigned short)port);
  addr.sin_addr.s_addr = htonl(0x7f000001u);
  if (bind(fd, (struct sockaddr *)&addr, sizeof addr) < 0) {
    perror("bind");
    exit(1);
  }
  if (listen(fd, 16) < 0) { perror("listen"); exit(1); }
  return fd;
}

int main(int argc, char **argv) {
  if (argc != 7) {
    fprintf(stderr, "usage: tls_interop_server P1 P2 P3 P4 CERTDIR READY\n");
    return 2;
  }
  int ports[4];
  for (int i = 0; i < 4; i++) ports[i] = atoi(argv[i + 1]);
  const char *certdir = argv[5];
  const char *ready = argv[6];

  SSL_CTX *modern = make_ctx(certdir, "server.pem", "server.key",
                             TLS1_2_VERSION, 0);
  SSL_CTX *old = make_ctx(certdir, "server.pem", "server.key",
                          TLS1_2_VERSION, TLS1_2_VERSION);
  SSL_CTX *ec = make_ctx(certdir, "ec-server.pem", "ec-server.key",
                         TLS1_3_VERSION, 0);
  SSL_CTX *deep = make_ctx(certdir, "deep-chain.pem", "deep-server.key",
                           TLS1_3_VERSION, 0);
  SSL_CTX *ctxs[4] = {modern, old, ec, deep};

  struct listener ls[4];
  pthread_t th[4];
  for (int i = 0; i < 4; i++) {
    ls[i].fd = listen_on(ports[i]);
    ls[i].ctx = ctxs[i];
  }
  FILE *f = fopen(ready, "w");
  if (f == NULL) { perror("ready"); return 1; }
  fclose(f);
  for (int i = 0; i < 4; i++) {
    if (pthread_create(&th[i], NULL, serve, &ls[i]) != 0) {
      fprintf(stderr, "pthread_create failed\n");
      return 1;
    }
    pthread_detach(th[i]);
  }
  for (;;) pause();
  return 0;
}
