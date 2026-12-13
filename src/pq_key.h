// Distributed under the MIT software license, see the accompanying file COPYING.
#ifndef BITCOIN_PQ_KEY_H
#define BITCOIN_PQ_KEY_H

#include <crypto/xwing.h>
#include <key.h>
#include <script/hybrid.h>

namespace pq {
// Private material for one pqtest role. Never apply Taproot or additive tweaks.
struct SigningKey {
    CKey schnorr;
    Key ml_seed;

    bool Public(Span<uint8_t> xonly, Span<uint8_t> mlpk) const;
    bool Sign(const uint256& digest, const std::string& context, Span<uint8_t> schnorr_sig, Span<uint8_t> ml_sig) const;
};
} // namespace pq
#endif
