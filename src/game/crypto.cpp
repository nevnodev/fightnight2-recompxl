// crypto.h: Monocypher 4 (src/game/monocypher, CC0 / 2-clause BSD, Loup Vaillant) built into this file, and the
// system's random bytes.
#include "crypto.h"

#include <cstring>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <bcrypt.h>
#pragma comment(lib, "bcrypt.lib")
#elif defined(__APPLE__) || defined(__ANDROID__)
#include <stdlib.h>  // arc4random_buf
#else
#include <unistd.h>  // getentropy
#endif

#include "monocypher/monocypher.h"
#include "monocypher/monocypher.c"

namespace fn2::crypto {
void Random(void* out, size_t n) {
#ifdef _WIN32
    BCryptGenRandom(nullptr, (PUCHAR)out, ULONG(n), BCRYPT_USE_SYSTEM_PREFERRED_RNG);
#elif defined(__APPLE__) || defined(__ANDROID__)
    arc4random_buf(out, n);
#else
    for (size_t at = 0; at < n; at += 256) getentropy((char*)out + at, n - at < 256 ? n - at : 256);
#endif
}

void KeyPair(uint8_t secret[32], uint8_t pub[32]) {
    Random(secret, 32);
    crypto_x25519_public_key(pub, secret);
}

bool SharedKey(uint8_t key[32], const uint8_t secret[32], const uint8_t pub[32], const uint8_t server[32]) {
    uint8_t shared[32];
    crypto_x25519(shared, secret, server);
    uint8_t zero = 0;
    for (uint8_t b : shared) zero |= b;
    if (!zero) return false;  // a key that makes nothing (a low-order point)
    uint8_t msg[8 + 64];
    std::memcpy(msg, "FN2S key", 8);
    std::memcpy(msg + 8, pub, 32);
    std::memcpy(msg + 40, server, 32);
    crypto_blake2b_keyed(key, 32, shared, 32, msg, sizeof msg);
    crypto_wipe(shared, sizeof shared);
    return true;
}

void Seal(const uint8_t key[32], const uint8_t nonce[12], const uint8_t* ad, size_t ad_n, const uint8_t* in, size_t n,
          uint8_t* out) {
    crypto_aead_ctx ctx;
    crypto_aead_init_ietf(&ctx, key, nonce);
    crypto_aead_write(&ctx, out, out + n, ad, ad_n, in, n);
    crypto_wipe(&ctx, sizeof ctx);
}

bool Open(const uint8_t key[32], const uint8_t nonce[12], const uint8_t* ad, size_t ad_n, const uint8_t* in, size_t n,
          uint8_t* out) {
    if (n < 16) return false;
    crypto_aead_ctx ctx;
    crypto_aead_init_ietf(&ctx, key, nonce);
    const bool ok = !crypto_aead_read(&ctx, out, in + n - 16, ad, ad_n, in, n - 16);
    crypto_wipe(&ctx, sizeof ctx);
    return ok;
}
}  // namespace fn2::crypto
