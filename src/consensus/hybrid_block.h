// Distributed under the MIT software license, see the accompanying file COPYING.
#ifndef BITCOIN_CONSENSUS_HYBRID_BLOCK_H
#define BITCOIN_CONSENSUS_HYBRID_BLOCK_H

#include <consensus/params.h>
#include <primitives/block.h>

namespace hybrid_block {
constexpr unsigned MAX_CHECKS = 6;
constexpr char TAG[] = "Reliquiae/PQTest/Block/v1";

std::optional<uint256> Commitment(const Consensus::BlockFederation& federation);
uint256 SignatureHash(const CBlockHeader& header, const uint256& genesis, const std::string& chain_id);
bool CheckPolicy(const CBlockHeader& header, const Consensus::Params& params);
bool Verify(const CBlockHeader& header, const Consensus::Params& params);
} // namespace hybrid_block
#endif
