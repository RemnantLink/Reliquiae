// Distributed under the MIT software license, see the accompanying file COPYING.
#include <pq_key.h>

#include <crypto/mldsa_sign.h>
#include <random.h>

namespace pq {
bool SigningKey::Public(Span<uint8_t> xonly, Span<uint8_t> mlpk) const
{
    if (!schnorr.IsValid() || xonly.size() != 32 || mlpk.size() != hybrid::ML_PUBLIC_BYTES) return false;
    const XOnlyPubKey x{schnorr.GetPubKey()};
    std::copy(x.begin(), x.end(), xonly.begin());
    Secret<4032> sk;
    return test_ml_keypair(mlpk.data(), sk.data(), ml_seed.data()) == 0;
}

bool SigningKey::Sign(const uint256& digest, const std::string& context, Span<uint8_t> schnorr_sig, Span<uint8_t> ml_sig) const
{
    if (!schnorr.IsValid() || schnorr_sig.size() != 64 || ml_sig.size() != hybrid::ML_SIGNATURE_BYTES) return false;
    uint256 aux;
    GetStrongRandBytes(aux.begin(), 32);
    if (!schnorr.SignSchnorr(digest, schnorr_sig, nullptr, aux)) return false;
    Secret<4032> sk;
    uint8_t pk[hybrid::ML_PUBLIC_BYTES];
    Key rnd;
    GetStrongRandBytes(rnd.data(), 32);
    return test_ml_keypair(pk, sk.data(), ml_seed.data()) == 0 &&
           test_ml_sign(ml_sig.data(), digest.begin(), digest.size(), reinterpret_cast<const uint8_t*>(context.data()),
                        context.size(), rnd.data(), sk.data()) == 0;
}
} // namespace pq
