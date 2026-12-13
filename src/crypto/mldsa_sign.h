// Test-only deterministic ML-DSA-65. Never use these keys for value.
#ifndef BITCOIN_TEST_MLDSA_SIGN_H
#define BITCOIN_TEST_MLDSA_SIGN_H
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif
int test_ml_keypair(uint8_t* pk, uint8_t* sk, const uint8_t* seed);
int test_ml_sign(uint8_t* sig, const uint8_t* message, size_t length, const uint8_t* context,
                 size_t context_length, const uint8_t* rnd, const uint8_t* sk);
#ifdef __cplusplus
}
#endif
#endif
