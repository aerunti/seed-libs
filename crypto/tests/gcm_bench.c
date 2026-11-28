/* Canonical C reference for the Seed GCM bench: the same operations through
 * OpenSSL, so the comparison is a shipped implementation rather than a
 * hand-written field routine of mine.
 *
 *   ctr  : AES-128-CTR over N blocks -- the keystream cost alone.
 *   gcm  : AES-128-GCM seal over N blocks -- keystream + authentication.
 *   diff : what authentication adds per block, which is the budget a GHASH fold
 *          has to fit into. GCM overlaps the fold with the counter mode, so this
 *          is a marginal cost, not a standalone GHASH measurement; say so when
 *          quoting it.
 *
 * Labels match crypto/tests/gcm_probe.sd so the shell wrapper can join rows.
 */
#include <openssl/evp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static double now_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1e9 + (double)ts.tv_nsec;
}

static int run(const EVP_CIPHER *c, const unsigned char *key,
               const unsigned char *iv, unsigned char *out, int len,
               int aad_len, int gcm, double *ns_out, int *blocks_out) {
    EVP_CIPHER_CTX *ctx = EVP_CIPHER_CTX_new();
    if (!ctx) return 0;
    unsigned char aad[5];
    memset(aad, 0xa5, sizeof aad);
    double t0 = now_ns();
    long reps = 1;
    double ns = 0.0;
    for (;;) {
        for (long r = 0; r < reps; r++) {
            if (EVP_EncryptInit_ex(ctx, c, NULL, key, iv) != 1) goto fail;
            if (gcm) {
                if (EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_SET_IVLEN, 12, NULL) != 1)
                    goto fail;
                int used = 0;
                if (EVP_EncryptUpdate(ctx, out, &used, aad, aad_len) != 1) goto fail;
                (void)used;
            }
            int used = 0;
            if (EVP_EncryptUpdate(ctx, out, &used, out, len) != 1) goto fail;
            int fin = 0;
            if (EVP_EncryptFinal_ex(ctx, out + used, &fin) != 1) goto fail;
            if (gcm) {
                unsigned char tag[16];
                if (EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_GET_TAG, 16, tag) != 1)
                    goto fail;
            }
        }
        ns = now_ns() - t0;
        if (ns > 60e6) break;
        reps *= 2;
        t0 = now_ns();
    }
    *ns_out = ns / (double)reps;
    *blocks_out = len / 16;
    EVP_CIPHER_CTX_free(ctx);
    return 1;
fail:
    EVP_CIPHER_CTX_free(ctx);
    return 0;
}

int main(void) {
    unsigned char key[16], iv[12];
    for (int i = 0; i < 16; i++) key[i] = (unsigned char)(i * 31 + 7);
    for (int i = 0; i < 12; i++) iv[i] = (unsigned char)(i * 17 + 3);
    int kb[] = {1, 4, 16};
    for (int s = 0; s < 3; s++) {
        int len = kb[s] * 1024;
        unsigned char *a = malloc((size_t)len + 64);
        unsigned char *b = malloc((size_t)len + 64);
        for (int i = 0; i < len; i++) a[i] = (unsigned char)(i * 7 + (i >> 8));
        memcpy(b, a, (size_t)len);
        double ns = 0.0;
        int blocks = 0;
        if (!run(EVP_aes_128_ctr(), key, iv, b, len, 0, 0, &ns, &blocks)) {
            fprintf(stderr, "ctr failed\n");
            return 1;
        }
        printf("ctr %d %d %lld\n", kb[s], blocks, (long long)(ns / blocks));
        if (!run(EVP_aes_128_gcm(), key, iv, b, len, 5, 1, &ns, &blocks)) {
            fprintf(stderr, "gcm failed\n");
            return 1;
        }
        printf("gcm %d %d %lld\n", kb[s], blocks, (long long)(ns / blocks));
        free(a);
        free(b);
    }
    return 0;
}
