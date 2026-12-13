// Encryption for the online server's protocol 3 (server/fn2_server.py): X25519 for the shared key, keyed BLAKE2b-256
// to derive it, ChaCha20-Poly1305 (RFC 8439, 12-byte nonce) to seal each message. Monocypher underneath.
#pragma once
#include <cstddef>
#include <cstdint>

namespace fn2::crypto {
void Random(void* out, size_t n);  // the system's secure random bytes
void KeyPair(uint8_t secret[32], uint8_t pub[32]);
// the shared key with a server: BLAKE2b-256 keyed by X25519(secret, server) of "FN2S key" + our public + server's
bool SharedKey(uint8_t key[32], const uint8_t secret[32], const uint8_t pub[32], const uint8_t server[32]);
// out: n bytes of cipher text, then the 16-byte tag
void Seal(const uint8_t key[32], const uint8_t nonce[12], const uint8_t* ad, size_t ad_n, const uint8_t* in, size_t n,
          uint8_t* out);
// in: cipher text then tag (n counts both); false when it was not sealed with this key
bool Open(const uint8_t key[32], const uint8_t nonce[12], const uint8_t* ad, size_t ad_n, const uint8_t* in, size_t n,
          uint8_t* out);
}  // namespace fn2::crypto
