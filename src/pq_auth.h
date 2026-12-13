// Distributed under the MIT software license, see the accompanying file COPYING.
#ifndef BITCOIN_PQ_AUTH_H
#define BITCOIN_PQ_AUTH_H

#include <pq_key.h>
#include <set>

class ArgsManager;
class CChainParams;

namespace pq {
constexpr size_t PUBLIC_SIZE{32 + hybrid::ML_PUBLIC_BYTES};
constexpr size_t PROOF_SIZE{PUBLIC_SIZE + 64 + hybrid::ML_SIGNATURE_BYTES};

struct AuthPolicy {
    uint256 roster;
    SigningKey local;
    std::array<uint8_t, PUBLIC_SIZE> pub{};
    std::string identity;
    std::set<std::string> pins, members;
    bool require{false};
    bool member{false};

    // Immutable once installed on the connection manager.
    explicit AuthPolicy(const CChainParams& params, const ArgsManager& args);
    bool Prove(const uint256& transcript, uint8_t role, Span<uint8_t> proof) const;
    bool Check(const uint256& transcript, uint8_t role, Span<const uint8_t> proof,
               std::string& peer, bool& verified) const;
};
} // namespace pq
#endif
