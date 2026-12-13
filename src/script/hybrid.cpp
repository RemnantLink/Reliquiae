// Distributed under the MIT software license, see the accompanying file COPYING.
#include <script/hybrid.h>

#include <hash.h>
#include <pubkey.h>
#include <script/interpreter.h>

#include <algorithm>

#define MLD_CONFIG_PARAMETER_SET 65
#define MLD_CONFIG_NO_RANDOMIZED_API
#define MLD_CONFIG_NO_KEYPAIR_API
#define MLD_CONFIG_NO_SIGN_API
#include <mldsa-native/mldsa/mldsa_native.h>

namespace hybrid {
static_assert(ML_PUBLIC_BYTES == MLDSA65_PUBLICKEYBYTES);
static_assert(ML_SIGNATURE_BYTES == MLDSA65_BYTES);
static constexpr unsigned char CONTEXT[] = "Reliquiae/PQTest/Spend/v1";

uint256 Commitment(const uint256& genesis, Span<const unsigned char> xonly, Span<const unsigned char> mlpk)
{
    assert(xonly.size() == 32 && mlpk.size() == ML_PUBLIC_BYTES);
    auto hash = TaggedHash("Reliquiae/PQTest/Key/v1");
    hash << genesis << SUITE << POLICY_AND_ALL;
    hash.write(AsBytes(xonly));
    hash.write(AsBytes(mlpk));
    return hash.GetSHA256();
}

uint256 SignatureHash(const PrecomputedTransactionData& data, uint32_t index)
{
    assert(data.m_hybrid_body && index < data.m_spent_outputs.size());
    const uint32_t fork_id{1};
    return (TaggedHash("Reliquiae/PQTest/Spend/v1") << data.m_hash_genesis_block
            << fork_id << SUITE << POLICY_AND_ALL << *data.m_hybrid_body << index).GetSHA256();
}

ScriptError Verify(const CScriptWitness& witness, Span<const unsigned char> program, const BaseSignatureChecker& checker)
{
    const auto& stack = witness.stack;
    if (stack.size() != 4) return SCRIPT_ERR_HYBRID_COUNT;
    if (stack[0].size() != 32 || stack[1].size() != ML_PUBLIC_BYTES ||
        stack[2].size() != 64 || stack[3].size() != ML_SIGNATURE_BYTES) {
        return SCRIPT_ERR_HYBRID_SIZE;
    }
    const auto* data = checker.GetPrecomputedTransactionData();
    if (!data || !data->m_hybrid_body || checker.GetnIn() >= data->m_spent_outputs.size()) {
        return SCRIPT_ERR_HYBRID_DATA;
    }
    const auto expected = Commitment(data->m_hash_genesis_block, stack[0], stack[1]);
    if (!std::equal(expected.begin(), expected.end(), program.begin(), program.end())) return SCRIPT_ERR_HYBRID_KEY;
    const auto digest = SignatureHash(*data, checker.GetnIn());
    if (!XOnlyPubKey{stack[0]}.VerifySchnorr(digest, stack[2])) return SCRIPT_ERR_HYBRID_SCHNORR;
    if (PQCP_MLDSA_NATIVE_MLDSA65_verify(stack[3].data(), digest.begin(), digest.size(),
                                       CONTEXT, sizeof(CONTEXT) - 1, stack[1].data()) != 0) {
        return SCRIPT_ERR_HYBRID_MLDSA;
    }
    return SCRIPT_ERR_OK;
}
} // namespace hybrid
