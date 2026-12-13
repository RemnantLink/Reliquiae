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
// Single account by default. All children require the full secret seed.
SigningKey Derive(const CKey& seed, const uint256& genesis, uint32_t account, bool change, uint32_t index);
CScript SpendScript(const SigningKey& key, const uint256& genesis);
CScriptWitness SpendWitness(const SigningKey* key = nullptr, const uint256& digest = {});
} // namespace pq
#endif
