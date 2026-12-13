// Distributed under the MIT software license, see the accompanying file COPYING.
#ifndef BITCOIN_CRYPTO_MLKEM_H
#define BITCOIN_CRYPTO_MLKEM_H

#define MLK_CONFIG_FILE <mlkem-native/mlkem/mlkem_native_config.h>
#define MLK_CONFIG_PARAMETER_SET 768
#define MLK_CONFIG_NAMESPACE_PREFIX pq768
#define MLK_CONFIG_NO_RANDOMIZED_API
#include <mlkem-native/mlkem/mlkem_native.h>

#include <stddef.h>
#ifdef __cplusplus
extern "C"
#endif
// The same upstream FIPS 202 implementation used inside ML-KEM.
void pq768_shake256(uint8_t* output, size_t outlen, const uint8_t* input, size_t inlen);

#endif
