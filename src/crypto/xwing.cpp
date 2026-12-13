// Distributed under the MIT software license, see the accompanying file COPYING.
#include <crypto/xwing.h>

#include <crypto/mlkem.h>
#include <crypto/sha3.h>
#include <monocypher/monocypher.h>

namespace pq {
static_assert(PublicKey{}.size() == MLKEM768_PUBLICKEYBYTES + 32);
static_assert(Ciphertext{}.size() == MLKEM768_CIPHERTEXTBYTES + 32);

static bool Agree(const uint8_t* scalar, const uint8_t* point, Key& x)
{
    // Reject noncanonical u coordinates (little endian, strictly below 2^255-19).
    static constexpr uint8_t ZERO[32]{};
    if (point[31] > 127 || (point[31] == 127 && point[0] >= 237 &&
        std::all_of(point + 1, point + 31, [](uint8_t b) { return b == 255; }))) return false;
    crypto_x25519(x.data(), scalar, point);
    return crypto_verify32(x.data(), ZERO) != 0;
}

void Combine(const Key& ml, const Key& x, Span<const uint8_t> ct_x, Span<const uint8_t> pk_x, Key& shared)
{
    assert(ct_x.size() == 32 && pk_x.size() == 32);
    static constexpr uint8_t LABEL[]{0x5c, 0x2e, 0x2f, 0x2f, 0x5e, 0x5c};
    SHA3_256 hash;
    hash.Write(ml).Write(x).Write(ct_x).Write(pk_x).Write(LABEL).Finalize(shared);
    memory_cleanse(&hash, sizeof(hash));
}

bool XWingKey::Generate(const Key& seed, PublicKey& pk)
{
    static_assert(sizeof(m_ml) == MLKEM768_SECRETKEYBYTES);
    Secret<96> expanded;
    pq768_shake256(expanded.data(), expanded.size(), seed.data(), seed.size());
    if (pq768_keypair_derand(pk.data(), m_ml.data(), expanded.data()) != 0) return false;
    std::copy_n(expanded.data() + 64, 32, m_x.begin());
    crypto_x25519_public_key(m_public_x.data(), m_x.data());
    std::copy(m_public_x.begin(), m_public_x.end(), pk.begin() + MLKEM768_PUBLICKEYBYTES);
    return true;
}

bool Encapsulate(const PublicKey& pk, const Secret<64>& coins, Ciphertext& ct, Key& shared)
{
    Key ml, x;
    const auto pk_x = Span{pk}.last(32);
    auto ct_x = Span{ct}.last(32);
    // The encapsulation API includes the FIPS 203 modulus check.
    if (pq768_enc_derand(ct.data(), ml.data(), pk.data(), coins.data()) != 0) return false;
    if (!Agree(coins.data() + 32, pk_x.data(), x)) return false;
    crypto_x25519_public_key(ct_x.data(), coins.data() + 32);
    Combine(ml, x, ct_x, pk_x, shared);
    return true;
}

bool XWingKey::Decapsulate(const Ciphertext& ct, Key& shared) const
{
    Key ml, x;
    const auto ct_x = Span{ct}.last(32);
    if (!Agree(m_x.data(), ct_x.data(), x)) return false;
    // Invalid ML-KEM ciphertexts implicitly produce a different secret.
    if (pq768_dec(ml.data(), ct.data(), m_ml.data()) != 0) return false;
    Combine(ml, x, ct_x, m_public_x, shared);
    return true;
}
} // namespace pq
