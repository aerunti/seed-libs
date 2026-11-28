/* OpenSSL side of the full-output differential test. Prints exactly the lines
 * differential.sd prints, from the same 31-bit LCG stream, so `diff` is the
 * whole check. */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <openssl/evp.h>
#include <openssl/kdf.h>
#include <openssl/core_names.h>

static unsigned long s = 20261123;

static unsigned step(void) {
  s = (s * 1103515245UL + 12345UL) & 0x7fffffffUL;
  return s;
}

static void rnd(unsigned char *b, int n) {
  for (int i = 0; i < n; i++) b[i] = (unsigned char)((step() >> 16) & 255);
}

static void hex(const unsigned char *b, int n) {
  for (int i = 0; i < n; i++) printf("%02x", b[i]);
}

static void sha256(const unsigned char *d, int n, unsigned char out[32]) {
  unsigned int l = 32;
  EVP_Digest(d, (size_t)n, out, &l, EVP_sha256(), NULL);
}

static void hmac(const unsigned char *k, int kn, const unsigned char *d, int dn,
                 unsigned char out[32]) {
  size_t l = 32;
  EVP_MAC *mac = EVP_MAC_fetch(NULL, "HMAC", NULL);
  EVP_MAC_CTX *c = EVP_MAC_CTX_new(mac);
  OSSL_PARAM p[1];
  p[0] = OSSL_PARAM_construct_utf8_string(OSSL_MAC_PARAM_DIGEST, "SHA256", 0);
  EVP_MAC_init(c, k, (size_t)kn, p);
  EVP_MAC_update(c, d, (size_t)dn);
  EVP_MAC_final(c, out, &l, 32);
  EVP_MAC_CTX_free(c);
  EVP_MAC_free(mac);
}

static int hkdf(const unsigned char *ikm, int ikn, const unsigned char *salt,
                int sn, const unsigned char *info, int infon,
                unsigned char *out, int outn) {
  EVP_PKEY_CTX *p = EVP_PKEY_CTX_new_id(EVP_PKEY_HKDF, NULL);
  size_t l = (size_t)outn;
  EVP_PKEY_derive_init(p);
  EVP_PKEY_CTX_set_hkdf_mode(p, EVP_PKEY_HKDEF_MODE_EXTRACT_AND_EXPAND);
  EVP_PKEY_CTX_set_hkdf_md(p, EVP_sha256());
  EVP_PKEY_CTX_set1_hkdf_salt(p, salt, sn);
  EVP_PKEY_CTX_set1_hkdf_key(p, ikm, ikn);
  EVP_PKEY_CTX_add1_hkdf_info(p, info, infon);
  int ok = EVP_PKEY_derive(p, out, &l) == 1;
  EVP_PKEY_CTX_free(p);
  return ok;
}

static int gcm_encrypt(const unsigned char *key, int kn, const unsigned char *iv,
                       const unsigned char *aad, int an, const unsigned char *pt,
                       int pn, unsigned char *out, unsigned char tag[16]) {
  const EVP_CIPHER *c = kn == 16 ? EVP_aes_128_gcm()
                    : kn == 24 ? EVP_aes_192_gcm() : EVP_aes_256_gcm();
  EVP_CIPHER_CTX *x = EVP_CIPHER_CTX_new();
  int l = 0, total = 0;
  EVP_EncryptInit_ex(x, c, NULL, NULL, NULL);
  EVP_CIPHER_CTX_ctrl(x, EVP_CTRL_GCM_SET_IVLEN, 12, NULL);
  EVP_EncryptInit_ex(x, NULL, NULL, key, iv);
  if (an > 0) EVP_EncryptUpdate(x, NULL, &l, aad, an);
  EVP_EncryptUpdate(x, out, &l, pt, pn);
  total = l;
  EVP_EncryptFinal_ex(x, out + total, &l);
  total += l;
  EVP_CIPHER_CTX_ctrl(x, EVP_CTRL_GCM_GET_TAG, 16, tag);
  EVP_CIPHER_CTX_free(x);
  return total;
}

static int gcm_decrypt(const unsigned char *key, int kn, const unsigned char *iv,
                       const unsigned char *aad, int an, const unsigned char *ct,
                       int cn, const unsigned char *tag, int tn,
                       unsigned char *out) {
  const EVP_CIPHER *c = kn == 16 ? EVP_aes_128_gcm()
                    : kn == 24 ? EVP_aes_192_gcm() : EVP_aes_256_gcm();
  EVP_CIPHER_CTX *x = EVP_CIPHER_CTX_new();
  int l = 0, total = 0;
  EVP_DecryptInit_ex(x, c, NULL, NULL, NULL);
  EVP_CIPHER_CTX_ctrl(x, EVP_CTRL_GCM_SET_IVLEN, 12, NULL);
  EVP_DecryptInit_ex(x, NULL, NULL, key, iv);
  if (an > 0) EVP_DecryptUpdate(x, NULL, &l, aad, an);
  EVP_DecryptUpdate(x, out, &l, ct, cn);
  total = l;
  EVP_CIPHER_CTX_ctrl(x, EVP_CTRL_GCM_SET_TAG, tn, (void *)tag);
  int ok = EVP_DecryptFinal_ex(x, out + total, &l) == 1;
  EVP_CIPHER_CTX_free(x);
  return ok;
}

static void x25519(const unsigned char *secret, const unsigned char *peer,
                   unsigned char out[32]) {
  EVP_PKEY *a = EVP_PKEY_new_raw_private_key(EVP_PKEY_X25519, NULL, secret, 32);
  EVP_PKEY *b = EVP_PKEY_new_raw_public_key(EVP_PKEY_X25519, NULL, peer, 32);
  EVP_PKEY_CTX *c = EVP_PKEY_CTX_new(a, NULL);
  size_t l = 32;
  EVP_PKEY_derive_init(c);
  EVP_PKEY_derive_set_peer(c, b);
  EVP_PKEY_derive(c, out, &l);
  EVP_PKEY_CTX_free(c);
  EVP_PKEY_free(a);
  EVP_PKEY_free(b);
}

static void x25519_public(const unsigned char *secret, unsigned char out[32]) {
  EVP_PKEY *a = EVP_PKEY_new_raw_private_key(EVP_PKEY_X25519, NULL, secret, 32);
  size_t l = 32;
  EVP_PKEY_get_raw_public_key(a, out, &l);
  EVP_PKEY_free(a);
}

int main(void) {
  unsigned char b0[70000], b1[70000], out[70000], tag[16];

  for (int i = 0; i < 256; i++) {
    rnd(b0, i);
    sha256(b0, i, out);
    printf("sha256 %d ", i); hex(out, 32); printf("\n");
  }
  rnd(b0, 1000); sha256(b0, 1000, out);
  printf("sha256 1000 "); hex(out, 32); printf("\n");
  rnd(b0, 65536); sha256(b0, 65536, out);
  printf("sha256 65536 "); hex(out, 32); printf("\n");

  for (int i = 0; i < 24; i++) {
    int kn = (i * 11) % 130, dn = (i * 29) % 200;
    rnd(b0, kn);
    rnd(b1, dn);
    hmac(b0, kn, b1, dn, out);
    printf("hmac %d ", i); hex(out, 32); printf("\n");
  }

  for (int i = 0; i < 12; i++) {
    int ikn = (i * 13) % 80, sn = (i % 3 == 0) ? 0 : 32, infon = (i * 7) % 60;
    int outn = 16 + i * 5;
    unsigned char ikm[80], salt[32], info[60];
    rnd(ikm, ikn);
    rnd(salt, sn);
    rnd(info, infon);
    hkdf(ikm, ikn, salt, sn, info, infon, out, outn);
    printf("hkdf %d ", i); hex(out, outn); printf("\n");
  }

  for (int i = 0; i < 30; i++) {
    int kn = 16 + (i % 3) * 8;
    int an = (i * 17) % 40, pn = (i * 37) % 300;
    unsigned char key[32], iv[12], aad[40], pt[300], ct[300], dec[300];
    rnd(key, kn);
    rnd(iv, 12);
    rnd(aad, an);
    rnd(pt, pn);
    int cn = gcm_encrypt(key, kn, iv, aad, an, pt, pn, ct, tag);
    int ok = 0;
    if (gcm_decrypt(key, kn, iv, aad, an, ct, cn, tag, 16, dec) &&
        cn == pn && memcmp(dec, pt, (size_t)pn) == 0)
      ok = 1;
    unsigned char bad[16];
    memcpy(bad, tag, 16);
    bad[15] ^= 1;
    if (!gcm_decrypt(key, kn, iv, aad, an, ct, cn, bad, 16, dec)) ok += 2;
    printf("gcm %d ", i); hex(ct, cn); hex(tag, 16); printf(" %d\n", ok);
  }

  for (int i = 0; i < 256; i++) {
    unsigned char secret[32], peer[32];
    rnd(secret, 32);
    rnd(peer, 32);
    x25519(secret, peer, out);
    printf("x25519 %d ", i); hex(out, 32); printf("\n");
  }
  rnd(b0, 32);
  x25519_public(b0, out);
  printf("x25519 base "); hex(out, 32); printf("\n");
  return 0;
}
