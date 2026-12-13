// Distributed under the MIT software license, see the accompanying file COPYING.
#include <consensus/hybrid_block.h>

#include <hash.h>
#include <pubkey.h>
#include <script/hybrid.h>

#define MLD_CONFIG_PARAMETER_SET 65
#define MLD_CONFIG_NO_RANDOMIZED_API
#define MLD_CONFIG_NO_KEYPAIR_API
#define MLD_CONFIG_NO_SIGN_API
#include <mldsa-native/mldsa/mldsa_native.h>

namespace hybrid_block {
static_assert(2 * PQTEST_THRESHOLD == MAX_CHECKS);
static_assert(hybrid::ML_PUBLIC_BYTES == MLDSA65_PUBLICKEYBYTES);
static_assert(hybrid::ML_SIGNATURE_BYTES == MLDSA65_BYTES);

std::optional<uint256> Commitment(const Consensus::BlockFederation& federation)
{
    const auto& keys = federation.signers;
    if (keys.size() > 8 || federation.threshold == 0 || federation.threshold > keys.size()) return std::nullopt;
    auto hash = TaggedHash("Reliquiae/PQTest/Roster/v1");
    hash << hybrid::SUITE << federation.threshold << static_cast<uint8_t>(keys.size());
    for (size_t i = 0; i < keys.size(); ++i) {
        const auto& member = keys[i];
        if (member.xonly.size() != 32 || member.mlpk.size() != hybrid::ML_PUBLIC_BYTES) return std::nullopt;
        for (size_t j = 0; j < i; ++j) {
            if (member.xonly == keys[j].xonly || member.mlpk == keys[j].mlpk) return std::nullopt;
        }
        hash.write(AsBytes(Span{member.xonly}));
        hash.write(AsBytes(Span{member.mlpk}));
    }
    return hash.GetSHA256();
}

uint256 SignatureHash(const CBlockHeader& header, const uint256& genesis, const std::string& chain_id)
{
    // Round zero only. The unsigned Elements ID includes the height, parent,
    // tx root (including the coinbase witness commitment) and both entries.
    return (TaggedHash(TAG) << genesis << chain_id << uint32_t{0} << header.GetHash()).GetSHA256();
}

static CScript WitnessProgram(const CScript& script)
{
    uint256 hash;
    CSHA256().Write(script.data(), script.size()).Finalize(hash.begin());
    return CScript() << OP_0 << ToByteVector(hash);
}

bool CheckPolicy(const CBlockHeader& header, const Consensus::Params& params)
{
    if (!params.block_federation || !header.block_height || !header.m_dynafed_params.m_proposed.IsNull() ||
        !header.proof.IsNull() || !header.proof.solution.empty()) return false;
    const auto root = Commitment(*params.block_federation);
    if (!root || params.signblockscript != (CScript() << OP_RETURN << ToByteVector(*root))) return false;
    const auto& current = header.m_dynafed_params.m_current;
    // Fixed roster, no rotation. Reconstruct the expected parameters even
    // during standalone header and disk checks, without trusting a proposal.
    const DynaFedParamEntry full{WitnessProgram(params.signblockscript), PQTEST_WITNESS_BYTES,
                                 WitnessProgram(params.fedpegScript), params.fedpegScript, {}};
    if (header.block_height == 1 || header.block_height % params.dynamic_epoch_length == 0) return current == full;
    const DynaFedParamEntry compact{full.m_signblockscript, PQTEST_WITNESS_BYTES, full.CalculateExtraRoot()};
    // Elements operator== omits the elided root.
    return current == compact && current.m_elided_root == compact.m_elided_root;
}

bool Verify(const CBlockHeader& header, const Consensus::Params& params)
{
    if (!CheckPolicy(header, params)) return false;
    const auto& federation = *params.block_federation;
    const auto& stack = header.m_signblock_witness.stack;
    const size_t k = federation.threshold;
    if (k == 0 || 2 * k > MAX_CHECKS || federation.signers.size() > 8 ||
        stack.size() != 1 + 2 * k || stack[0].size() != 1) return false;

    // Reserve both checks for each selected bit before any crypto. No
    // signature search or retry against a different member is allowed.
    const unsigned bitmap = stack[0][0];
    if (bitmap >> federation.signers.size()) return false;
    unsigned checks = 0;
    for (size_t i = 0; i < federation.signers.size(); ++i) {
        if (bitmap & (1U << i)) checks += 2;
    }
    if (checks > MAX_CHECKS || checks != 2 * k) return false;
    for (size_t i = 1; i < stack.size(); i += 2) {
        if (stack[i].size() != 64 || stack[i + 1].size() != hybrid::ML_SIGNATURE_BYTES) return false;
    }
    if (header.m_signblock_witness.GetSerializedSize() != PQTEST_WITNESS_BYTES) return false;

    const auto digest = SignatureHash(header, params.hashGenesisBlock, federation.chain_id);
    size_t pos = 1;
    for (size_t i = 0; i < federation.signers.size(); ++i) {
        if (!(bitmap & (1U << i))) continue;
        const auto& member = federation.signers[i];
        if (!XOnlyPubKey{member.xonly}.VerifySchnorr(digest, stack[pos])) return false;
        if (PQCP_MLDSA_NATIVE_MLDSA65_verify(stack[pos + 1].data(), digest.begin(), digest.size(),
                                           reinterpret_cast<const unsigned char*>(TAG), sizeof(TAG) - 1,
                                           member.mlpk.data()) != 0) return false;
        pos += 2;
    }
    return true;
}
} // namespace hybrid_block
