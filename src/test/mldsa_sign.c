// Distributed under the MIT software license, see the accompanying file COPYING.
#include "mldsa_sign.h"
#define MLD_CONFIG_PARAMETER_SET 65
#define MLD_CONFIG_NO_VERIFY_API
#define MLD_CONFIG_NO_RANDOMIZED_API
#define MLD_CONFIG_NAMESPACE_PREFIX pqtest
#include <mldsa-native/mldsa/mldsa_native.h>

int test_ml_keypair(uint8_t* pk, uint8_t* sk, const uint8_t* seed)
{
    return pqtest_keypair_internal(pk, sk, seed);
}

int test_ml_sign(uint8_t* sig, const uint8_t* message, size_t length, const uint8_t* context,
                 size_t context_length, const uint8_t* rnd, const uint8_t* sk)
{
    uint8_t prefix[MLD_DOMAIN_SEPARATION_MAX_BYTES];
    size_t n = pqtest_prepare_domain_separation_prefix(prefix, NULL, 0, context, context_length, MLD_PREHASH_NONE);
    if (!n) return -1;
    return pqtest_signature_internal(sig, message, length, prefix, n, rnd, sk, 0);
}

#include <mldsa-native/mldsa/mldsa_native.c>
