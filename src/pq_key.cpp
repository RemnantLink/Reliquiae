// Distributed under the MIT software license, see the accompanying file COPYING.
#include <pq_key.h>

#include <crypto/mldsa_sign.h>
#include <random.h>
#include <crypto/common.h>
#include <crypto/hkdf_sha256_32.h>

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

SigningKey Derive(const CKey& seed, const uint256& genesis, uint32_t account, bool change, uint32_t index)
{
    constexpr uint32_t HARDENED{0x80000000};
    if (!seed.IsValid() || account >= HARDENED || index >= HARDENED) throw std::invalid_argument("Invalid pqh path");
    CHKDF_HMAC_SHA256_L32 hkdf{seed.begin(), seed.size(), "Reliquiae/PQTest/Wallet/v1"};
    auto expand = [&](uint32_t purpose, uint32_t retry, Key& out) {
        std::string info(genesis.begin(), genesis.end());
        info.push_back(hybrid::SUITE);
        uint8_t path[20];
        WriteLE32(path, account | HARDENED);
        WriteLE32(path + 4, purpose | HARDENED);
        WriteLE32(path + 8, uint32_t(change) | HARDENED);
        WriteLE32(path + 12, index | HARDENED);
        WriteLE32(path + 16, retry);
        info.append(reinterpret_cast<const char*>(path), sizeof(path));
        hkdf.Expand32(info, out.data());
    };
    SigningKey child;
    expand(2, 0, child.ml_seed);
    Key scalar;
    for (uint32_t retry = 0; ; ++retry) {
        expand(1, retry, scalar);
        child.schnorr.Set(scalar.begin(), scalar.end(), true);
        if (child.schnorr.IsValid()) break;
    }
    memory_cleanse(&hkdf, sizeof(hkdf));
    return child;
}

CScript SpendScript(const SigningKey& key, const uint256& genesis)
{
    uint8_t x[32], mlpk[hybrid::ML_PUBLIC_BYTES];
    if (!key.Public(x, mlpk)) throw std::runtime_error("pqtest key generation failed");
    const auto h = hybrid::Commitment(genesis, x, mlpk);
    return CScript() << OP_3 << std::vector<uint8_t>(h.begin(), h.end());
}

CScriptWitness SpendWitness(const SigningKey* key, const uint256& digest)
{
    CScriptWitness witness;
    auto& w = witness.stack;
    for (size_t size : {size_t{32}, hybrid::ML_PUBLIC_BYTES, size_t{64}, hybrid::ML_SIGNATURE_BYTES}) w.emplace_back(size);
    // Without a key, supply exactly the serialized witness shape for fee estimation.
    if (key && (!key->Public(w[0], w[1]) || !key->Sign(digest, "Reliquiae/PQTest/Spend/v1", w[2], w[3]))) {
        witness.SetNull();
    }
    return witness;
}
} // namespace pq
