// HMAC-SHA256 for the host tests: macOS CommonCrypto, or OpenSSL elsewhere.
// (On the panel, gamepad_link.c uses mbedTLS.)
#pragma once
#include <stddef.h>
#include <stdint.h>
#ifdef __APPLE__
#include <CommonCrypto/CommonHMAC.h>
static inline void hmac_sha256_host(const uint8_t *key, size_t kl, const uint8_t *m, size_t n, uint8_t out[32])
{
    CCHmac(kCCHmacAlgSHA256, key, kl, m, n, out);
}
#else
#include <openssl/hmac.h>
static inline void hmac_sha256_host(const uint8_t *key, size_t kl, const uint8_t *m, size_t n, uint8_t out[32])
{
    unsigned int len = 32;
    HMAC(EVP_sha256(), key, (int)kl, m, n, out, &len);
}
#endif
