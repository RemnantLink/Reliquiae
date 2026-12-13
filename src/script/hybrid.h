// Distributed under the MIT software license, see the accompanying file COPYING.
#ifndef BITCOIN_SCRIPT_HYBRID_H
#define BITCOIN_SCRIPT_HYBRID_H

#include <script/script.h>
#include <script/script_error.h>
#include <span.h>
#include <uint256.h>

class BaseSignatureChecker;
struct PrecomputedTransactionData;

namespace hybrid {
constexpr uint8_t SUITE = 1;
constexpr uint8_t POLICY_AND_ALL = 1;
constexpr size_t WITNESS_BYTES = 5366;
constexpr size_t ML_PUBLIC_BYTES = 1952;
constexpr size_t ML_SIGNATURE_BYTES = 3309;

inline bool IsProgram(const CScript& script)
{
    return script.size() == 34 && script[0] == OP_3 && script[1] == 32;
}

uint256 Commitment(const uint256& genesis, Span<const unsigned char> xonly, Span<const unsigned char> mlpk);
uint256 SignatureHash(const PrecomputedTransactionData& data, uint32_t index);
ScriptError Verify(const CScriptWitness& witness, Span<const unsigned char> program, const BaseSignatureChecker& checker);
} // namespace hybrid
#endif
