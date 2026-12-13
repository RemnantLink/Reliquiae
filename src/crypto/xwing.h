// Distributed under the MIT software license, see the accompanying file COPYING.
#ifndef BITCOIN_CRYPTO_XWING_H
#define BITCOIN_CRYPTO_XWING_H

#include <span.h>
#include <support/cleanse.h>

#include <array>
#include <cstdint>

namespace pq {
template <size_t N>
struct Secret : std::array<uint8_t, N> {
    ~Secret() { memory_cleanse(this->data(), N); }
};

using Key = Secret<32>;
using PublicKey = std::array<uint8_t, 1216>;
using Ciphertext = std::array<uint8_t, 1120>;

// draft-connolly-cfrg-xwing-kem-11. Callers must supply fresh random
// seeds for each connection. Explicit coins allow deterministic KATs.
class XWingKey
{
    Secret<2400> m_ml;
    Key m_x;
    std::array<uint8_t, 32> m_public_x;

public:
    bool Generate(const Key& seed, PublicKey& pk);
    bool Decapsulate(const Ciphertext& ct, Key& shared) const;
};

bool Encapsulate(const PublicKey& pk, const Secret<64>& coins, Ciphertext& ct, Key& shared);
void Combine(const Key& ml, const Key& x, Span<const uint8_t> ct_x, Span<const uint8_t> pk_x, Key& shared);
} // namespace pq
#endif
