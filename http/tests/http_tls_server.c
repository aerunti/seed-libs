/* http_tls_server.c — TLS HTTP fixture for the http_tls gate (client half).
 *
 * Serves the same handler as the Python fixture in http_tls.sh on three
 * listeners: IPv4 valid, IPv6 valid (with the Host check for
 * /host-header against expected_host) and IPv4 with the expired leaf.
 *
 *   http_tls_server P4 P6 PEXPIRED CERTDIR EXPECTED_HOST6 READY
 *
 * CERTDIR holds server.pem/server.key/expired.pem/ca.pem.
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

struct ctxinfo {
  SSL_CTX *ctx;
  const char *expected_host;   /* NULL: no Host check */
};

static void respond(SSL *ssl, int status, const char *reason,
                    const char *body, const char *location, int with_length) {
  char head[1024];
  int at = snprintf(head, sizeof head, "HTTP/1.1 %d %s\r\n", status, reason);
  if (location != NULL) {
    at += snprintf(head + at, sizeof head - at, "Location: %s\r\n", location);
  }
  if (with_length) {
    at += snprintf(head + at, sizeof head - at, "Content-Length: %zu\r\n",
                   strlen(body));
  }
  at += snprintf(head + at, sizeof head - at, "Connection: close\r\n\r\n");
  if (send_all(ssl, head, (size_t)at) != 0) return;
  if (body != NULL && body[0] != 0) send_all(ssl, body, strlen(body));
}

static void handle(int fd, struct ctxinfo *info) {
  SSL *ssl = SSL_new(info->ctx);
  if (ssl == NULL) { close(fd); return; }
  SSL_set_fd(ssl, fd);
  if (SSL_accept(ssl) != 1) {
    ERR_clear_error();
    SSL_free(ssl);
    close(fd);
    return;
  }
  char req[16384];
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
  char method[16] = {0}, path[512] = {0};
  sscanf(req, "%15s %511s", method, path);
  int abrupt = strcmp(path, "/abrupt-close") == 0;
  char host[512] = {0};
  const char *hp = strstr(req, "\r\nHost: ");
  if (hp != NULL) {
    hp += 8;
    size_t n = 0;
    while (hp[n] != 0 && hp[n] != '\r' && n < sizeof host - 1) {
      host[n] = hp[n];
      n++;
    }
    host[n] = 0;
  }

  if (strcmp(method, "POST") == 0) {
    int authorized = strcmp(path, "/echo") == 0 &&
                     strstr(req, "\r\nAuthorization: Bearer seed-test") != NULL;
    int idem = strstr(req, "\r\nIdempotency-Key:") != NULL;
    if (authorized && idem) {
      respond(ssl, 200, "OK", "{\"authorized\":true,\"idempotent\":true}",
              NULL, 1);
    } else if (strcmp(path, "/echo") != 0) {
      respond(ssl, 404, "Not Found",
              "{\"authorized\":false,\"error\":\"not found\"}", NULL, 1);
    } else {
      respond(ssl, 401, "Unauthorized", "{\"authorized\":false}", NULL, 1);
    }
  } else if (strcmp(path, "/host-header") == 0 &&
             info->expected_host != NULL &&
             strcmp(host, info->expected_host) != 0) {
    respond(ssl, 400, "Bad Request", "bad host", NULL, 1);
  } else if (strcmp(path, "/close-delimited") == 0) {
    respond(ssl, 200, "OK", "close-delimited", NULL, 0);
  } else if (strcmp(path, "/abrupt-close") == 0) {
    respond(ssl, 200, "OK", "truncated", NULL, 0);
  } else if (strcmp(path, "/redirect") == 0) {
    respond(ssl, 302, "Found", "", "/ok", 1);
  } else if (strcmp(path, "/loop") == 0) {
    respond(ssl, 302, "Found", "", "/loop", 1);
  } else if (strcmp(path, "/cross") == 0) {
    respond(ssl, 302, "Found", "", "https://example.invalid/", 1);
  } else {
    respond(ssl, 200, "OK", "ok", NULL, 1);
  }
  if (!abrupt) SSL_shutdown(ssl);
  SSL_free(ssl);
  close(fd);
}

struct listener {
  int fd;
  struct ctxinfo info;
};

struct conn {
  int fd;
  struct ctxinfo *info;
};

static void *handle_thread(void *arg) {
  struct conn *c = (struct conn *)arg;
  handle(c->fd, c->info);
  free(c);
  return NULL;
}

static void *serve(void *arg) {
  struct listener *l = (struct listener *)arg;
  for (;;) {
    int c = accept(l->fd, NULL, NULL);
    if (c < 0) continue;
    struct conn *job = malloc(sizeof *job);
    if (job == NULL) { close(c); continue; }
    job->fd = c;
    job->info = &l->info;
    pthread_t th;
    if (pthread_create(&th, NULL, handle_thread, job) == 0) pthread_detach(th);
    else { free(job); close(c); }
  }
  return NULL;
}

static SSL_CTX *make_ctx(const char *dir, const char *cert, const char *key) {
  SSL_CTX *ctx = SSL_CTX_new(TLS_server_method());
  if (ctx == NULL) { ERR_print_errors_fp(stderr); exit(1); }
  char path[4096];
  snprintf(path, sizeof path, "%s/%s", dir, cert);
  if (SSL_CTX_use_certificate_chain_file(ctx, path) != 1) {
    fprintf(stderr, "cert failed: %s\n", path);
    exit(1);
  }
  snprintf(path, sizeof path, "%s/%s", dir, key);
  if (SSL_CTX_use_PrivateKey_file(ctx, path, SSL_FILETYPE_PEM) != 1) {
    fprintf(stderr, "key failed: %s\n", path);
    exit(1);
  }
  return ctx;
}

static int listen_on(int family, const void *addr, socklen_t alen, int port) {
  int fd = socket(family, SOCK_STREAM, 0);
  if (fd < 0) { perror("socket"); exit(1); }
  int one = 1;
  setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
  unsigned char sa[sizeof(struct sockaddr_in6)];
  memset(sa, 0, sizeof sa);
  if (family == AF_INET) {
    struct sockaddr_in *v4 = (struct sockaddr_in *)sa;
    v4->sin_family = AF_INET;
    v4->sin_port = htons((unsigned short)port);
    memcpy(&v4->sin_addr, addr, 4);
    if (bind(fd, (struct sockaddr *)v4, sizeof *v4) < 0) {
      perror("bind");
      exit(1);
    }
  } else {
    struct sockaddr_in6 *v6 = (struct sockaddr_in6 *)sa;
    v6->sin6_family = AF_INET6;
    v6->sin6_port = htons((unsigned short)port);
    memcpy(&v6->sin6_addr, addr, 16);
    if (bind(fd, (struct sockaddr *)v6, sizeof *v6) < 0) {
      perror("bind");
      exit(1);
    }
  }
  if (listen(fd, 16) < 0) { perror("listen"); exit(1); }
  return fd;
}

int main(int argc, char **argv) {
  if (argc != 7) {
    fprintf(stderr,
            "usage: http_tls_server P4 P6 PEXPIRED CERTDIR EXPECTED_HOST6 READY\n");
    return 2;
  }
  int p4 = atoi(argv[1]), p6 = atoi(argv[2]), pexp = atoi(argv[3]);
  const char *dir = argv[4];
  const char *expected6 = argv[5];
  const char *ready = argv[6];

  SSL_CTX *valid = make_ctx(dir, "server.pem", "server.key");
  SSL_CTX *expired = make_ctx(dir, "expired.pem", "server.key");
  unsigned char loop4[4] = {127, 0, 0, 1};
  unsigned char loop6[16] = {0};
  loop6[15] = 1;

  struct listener ls[3];
  ls[0].fd = listen_on(AF_INET, loop4, 4, p4);
  ls[0].info.ctx = valid;
  ls[0].info.expected_host = NULL;
  ls[1].fd = listen_on(AF_INET6, loop6, 16, p6);
  ls[1].info.ctx = valid;
  ls[1].info.expected_host = expected6;
  ls[2].fd = listen_on(AF_INET, loop4, 4, pexp);
  ls[2].info.ctx = expired;
  ls[2].info.expected_host = NULL;
  FILE *f = fopen(ready, "w");
  if (f == NULL) { perror("ready"); return 1; }
  fclose(f);
  pthread_t th[3];
  for (int i = 0; i < 3; i++) {
    if (pthread_create(&th[i], NULL, serve, &ls[i]) != 0) {
      fprintf(stderr, "pthread_create failed\n");
      return 1;
    }
    pthread_detach(th[i]);
  }
  for (;;) pause();
  return 0;
}
