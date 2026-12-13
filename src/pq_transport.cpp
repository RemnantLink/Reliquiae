// Distributed under the MIT software license, see the accompanying file COPYING.
#include <pq_transport.h>
#include <pq_auth.h>

#include <chainparams.h>
#include <crypto/hkdf_sha256_32.h>
#include <crypto/poly1305.h>
#include <crypto/sha256.h>
#include <monocypher/monocypher.h>
#include <random.h>

#include <string>

namespace pq {
namespace {
constexpr size_t CONFIRM{32 + PROOF_SIZE + CHACHA20_POLY1305_AEAD_AAD_LEN + POLY1305_TAGLEN};
constexpr size_t NONCE{16};
constexpr size_t LENGTH{CHACHA20_POLY1305_AEAD_AAD_LEN};
constexpr size_t OVERHEAD{LENGTH + POLY1305_TAGLEN};
constexpr uint8_t INITIATOR{1}, RESPONDER{2};

void Expand(CHKDF_HMAC_SHA256_L32& hkdf, const std::string& purpose, Key& key)
{
    hkdf.Expand32("Reliquiae/PQTest/Transport/v1/" + purpose + '\0', key.data());
}

// Accumulate only bytes actually received, never allocate from an unverified length.
bool Fill(Bytes& partial, Span<const uint8_t>& input, size_t target)
{
    assert(target >= partial.size());
    const size_t n = std::min(target - partial.size(), input.size());
    partial.insert(partial.end(), input.begin(), input.begin() + n);
    input = input.subspan(n);
    return partial.size() == target;
}
} // namespace

Schedule::Schedule(const Key& shared, Span<const uint8_t> hello, Span<const uint8_t> reply)
{
    static constexpr uint8_t CONTEXT[] = "Reliquiae/PQTest/Transport/v1";
    CSHA256().Write(CONTEXT, sizeof(CONTEXT)).Write(hello.data(), hello.size())
        .Write(reply.data(), reply.size()).Finalize(transcript.begin());
    CHKDF_HMAC_SHA256_L32 hkdf{shared.data(), shared.size(), std::string(transcript.begin(), transcript.end())};
    Expand(hkdf, "initiator/finished", i_finished);
    Expand(hkdf, "responder/finished", r_finished);
    Expand(hkdf, "initiator/traffic", i_send);
    Expand(hkdf, "responder/traffic", r_send);
    Expand(hkdf, "session", session);
    memory_cleanse(&hkdf, sizeof(hkdf));
}

Direction::Direction(const Key& seed, const Key& session) : m_session{session}, m_next{seed}
{
    Rekey();
}

Direction::~Direction()
{
    memory_cleanse(m_cipher.get(), sizeof(*m_cipher));
}

void Direction::Rekey()
{
    Key length, payload;
    CHKDF_HMAC_SHA256_L32 hkdf{m_next.data(), m_next.size(), std::string(m_session.begin(), m_session.end())};
    Expand(hkdf, "length", length);
    Expand(hkdf, "payload", payload);
    Expand(hkdf, "rekey", m_next);
    memory_cleanse(&hkdf, sizeof(hkdf));
    if (m_cipher) memory_cleanse(m_cipher.get(), sizeof(*m_cipher));
    m_cipher = std::make_unique<ChaCha20Poly1305AEAD>(length.data(), length.size(), payload.data(), payload.size());
    m_seq = 0;
}

bool Direction::Crypt(Span<uint8_t> record, bool encrypt)
{
    if (!m_cipher->Crypt(m_seq, m_seq / AAD_PACKAGES_PER_ROUND, (m_seq % AAD_PACKAGES_PER_ROUND) * LENGTH,
                         record.data(), record.size(), record.data(),
                         record.size() - (encrypt ? POLY1305_TAGLEN : 0), encrypt)) return false;
    if (++m_seq == REKEY_INTERVAL) Rekey();
    return true;
}

Bytes Direction::Seal(Span<const uint8_t> header, Span<const uint8_t> body)
{
    assert(header.size() <= MAX_CHUNK);
    Bytes out;
    const size_t total = header.size() + body.size();
    out.reserve(total + ((total + MAX_CHUNK - 1) / MAX_CHUNK) * OVERHEAD);
    while (!header.empty() || !body.empty()) {
        const size_t n = std::min(MAX_CHUNK, header.size() + body.size());
        const size_t offset = out.size();
        out.resize(offset + n + OVERHEAD);
        auto record = Span{out}.subspan(offset);
        record[0] = n;
        record[1] = n >> 8;
        record[2] = n >> 16;
        auto dest = std::copy(header.begin(), header.end(), record.begin() + LENGTH);
        std::copy_n(body.begin(), n - header.size(), dest);
        body = body.subspan(n - header.size());
        header = {};
        if (!Crypt(record, true)) return {};
    }
    return out;
}

bool Direction::Open(Span<const uint8_t>& input, Bytes& partial, Bytes& plaintext)
{
    if (partial.size() < LENGTH && !Fill(partial, input, LENGTH)) return true;
    uint32_t n;
    m_cipher->GetLength(&n, m_seq / AAD_PACKAGES_PER_ROUND, (m_seq % AAD_PACKAGES_PER_ROUND) * LENGTH, partial.data());
    if (n == 0 || n > MAX_CHUNK) return false;
    if (!Fill(partial, input, n + OVERHEAD)) return true;
    if (!Crypt(partial, false)) return false;
    plaintext.assign(partial.begin() + LENGTH, partial.end() - POLY1305_TAGLEN);
    partial.clear();
    return true;
}

Bytes Transport::Prefix(uint8_t role) const
{
    Bytes result = m_prefix;
    result.push_back(role);
    return result;
}

Transport::Transport(const CChainParams& params, bool initiator, Bytes& initial, std::shared_ptr<const AuthPolicy> auth)
    : m_state{initiator ? State::REPLY : State::HELLO}, m_prefix{'R','P','Q','T', 1, 1}, m_auth{std::move(auth)}
{
    if (!m_auth) {
        m_state = State::FAILED;
        return;
    }
    const auto& magic = params.MessageStart();
    const auto& genesis = params.HashGenesisBlock();
    m_prefix.insert(m_prefix.end(), std::begin(magic), std::end(magic));
    m_prefix.insert(m_prefix.end(), genesis.begin(), genesis.end());
    if (!initiator) return;

    m_private = std::make_unique<XWingKey>();
    Key seed;
    GetStrongRandBytes(seed.data(), seed.size());
    PublicKey pk;
    if (!m_private->Generate(seed, pk)) {
        m_state = State::FAILED;
        return;
    }
    m_hello = Prefix(INITIATOR);
    m_hello.resize(m_hello.size() + NONCE);
    GetStrongRandBytes(m_hello.data() + m_hello.size() - NONCE, NONCE);
    m_hello.insert(m_hello.end(), pk.begin(), pk.end());
    initial = m_hello;
}

void Transport::Install(const Schedule& keys, bool initiator)
{
    m_send = std::make_unique<Direction>(initiator ? keys.i_send : keys.r_send, keys.session);
    m_recv = std::make_unique<Direction>(initiator ? keys.r_send : keys.i_send, keys.session);
}

// Record zero carries both Finished and the static proof. Do not publish
// either traffic direction to application code until policy has passed.
bool Transport::Prove(const Schedule& keys, bool initiator, Bytes& output)
{
    const auto& finished = initiator ? keys.i_finished : keys.r_finished;
    Bytes plain(finished.begin(), finished.end());
    plain.resize(32 + PROOF_SIZE);
    if (!m_auth->Prove(keys.transcript, initiator ? INITIATOR : RESPONDER, Span{plain}.subspan(32))) return false;
    const auto wire = m_send->Seal({}, plain);
    if (wire.size() != CONFIRM) return false;
    output.insert(output.end(), wire.begin(), wire.end());
    return true;
}

bool Transport::Check(const Schedule& keys, bool initiator, Span<const uint8_t> record)
{
    const auto& finished = initiator ? keys.i_finished : keys.r_finished;
    Bytes partial, plain;
    return m_recv->Open(record, partial, plain) && record.empty() && plain.size() == 32 + PROOF_SIZE &&
           crypto_verify32(finished.data(), plain.data()) == 0 &&
           m_auth->Check(keys.transcript, initiator ? INITIATOR : RESPONDER, Span{plain}.subspan(32), m_peer, m_verified);
}

bool Transport::Process(Bytes& output)
{
    if (m_state == State::FINISHED) {
        auto keys = std::move(m_pending);
        if (!Check(*keys, true, m_partial)) return false;
        m_state = State::READY;
        return true;
    }

    Key shared;
    const auto material = m_partial.begin() + m_prefix.size() + 1 + NONCE;
    if (m_state == State::HELLO) {
        PublicKey pk;
        std::copy_n(material, pk.size(), pk.begin());
        Secret<64> coins;
        GetStrongRandBytes(coins.data(), 32);
        GetStrongRandBytes(coins.data() + 32, 32);
        Ciphertext ct;
        if (!Encapsulate(pk, coins, ct, shared)) return false;
        output = Prefix(RESPONDER);
        output.resize(output.size() + NONCE);
        GetStrongRandBytes(output.data() + output.size() - NONCE, NONCE);
        output.insert(output.end(), ct.begin(), ct.end());
        m_pending = std::make_unique<Schedule>(shared, m_partial, output);
        Install(*m_pending, false);
        if (!Prove(*m_pending, false, output)) return false;
        m_state = State::FINISHED;
        return true;
    }

    Ciphertext ct;
    std::copy_n(material, ct.size(), ct.begin());
    const bool ok = m_private->Decapsulate(ct, shared);
    m_private.reset();
    if (!ok) return false;
    Schedule keys{shared, m_hello, Span{m_partial}.first(m_partial.size() - CONFIRM)};
    Install(keys, true);
    if (!Check(keys, false, Span{m_partial}.last(CONFIRM)) || !Prove(keys, true, output)) return false;
    m_hello.clear();
    m_state = State::READY;
    return true;
}

bool Transport::Handshake(Span<const uint8_t>& input, Bytes& output)
{
    output.clear();
    if (Failed() || Ready()) return false;
    size_t target = CONFIRM;
    if (m_state != State::FINISHED) {
        const bool hello = m_state == State::HELLO;
        const auto prefix = Prefix(hello ? INITIATOR : RESPONDER);
        target = prefix.size() + NONCE + (hello ? PublicKey{}.size() : Ciphertext{}.size() + CONFIRM);
        if (m_partial.size() < prefix.size()) {
            Fill(m_partial, input, prefix.size());
            if (!std::equal(m_partial.begin(), m_partial.end(), prefix.begin())) {
                m_state = State::FAILED;
                return false;
            }
        }
    }
    if (!Fill(m_partial, input, target)) return true;
    if (!Process(output)) {
        m_state = State::FAILED;
        output.clear();
    }
    m_send_ready = Ready();
    m_partial.clear();
    return !Failed();
}

Bytes Transport::Send(Span<const uint8_t> header, Span<const uint8_t> body)
{
    return m_send_ready ? m_send->Seal(header, body) : Bytes{};
}

bool Transport::Receive(Span<const uint8_t>& input, Bytes& plaintext)
{
    plaintext.clear();
    if (!Ready() || !m_recv->Open(input, m_partial, plaintext)) {
        m_state = State::FAILED;
        return false;
    }
    return true;
}
} // namespace pq
