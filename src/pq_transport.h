// Distributed under the MIT software license, see the accompanying file COPYING.
#ifndef BITCOIN_PQ_TRANSPORT_H
#define BITCOIN_PQ_TRANSPORT_H

#include <crypto/chacha_poly_aead.h>
#include <crypto/xwing.h>

#include <uint256.h>
#include <chrono>
#include <memory>
#include <vector>

class CChainParams;

namespace pq {
using Bytes = std::vector<uint8_t>;

struct AuthPolicy;
struct Schedule {
    uint256 transcript;
    Key i_finished, r_finished, i_send, r_send, session;
    Schedule(const Key& shared, Span<const uint8_t> hello, Span<const uint8_t> reply);
};

// One writer per direction. No shared counter or cipher state.
class Direction
{
    std::unique_ptr<ChaCha20Poly1305AEAD> m_cipher;
    const Key m_session;
    Key m_next;
    uint64_t m_seq{0};

    void Rekey();
    bool Crypt(Span<uint8_t> record, bool encrypt);

public:
    static constexpr size_t MAX_CHUNK{65536};
    static constexpr size_t REKEY_INTERVAL{1024};
    Direction(const Key& seed, const Key& session);
    ~Direction();
    Direction(const Direction&) = delete;
    Direction& operator=(const Direction&) = delete;
    Bytes Seal(Span<const uint8_t> header, Span<const uint8_t> body);
    bool Open(Span<const uint8_t>& input, Bytes& partial, Bytes& plaintext);
};

class Transport
{
    enum class State { HELLO, REPLY, FINISHED, READY, FAILED };
    State m_state;
    Bytes m_prefix, m_hello, m_partial;
    std::unique_ptr<XWingKey> m_private;
    std::shared_ptr<const AuthPolicy> m_auth;
    std::string m_peer;
    bool m_verified{false};
    // Immutable after publication, unlike m_state which may change on a bad record.
    bool m_send_ready{false};
    bool Prove(const Schedule& keys, bool initiator, Bytes& output);
    bool Check(const Schedule& keys, bool initiator, Span<const uint8_t> record);
    std::unique_ptr<Schedule> m_pending;
    std::unique_ptr<Direction> m_send, m_recv;
    const std::chrono::steady_clock::time_point m_start{std::chrono::steady_clock::now()};

    Bytes Prefix(uint8_t role) const;
    void Install(const Schedule& keys, bool initiator);
    bool Process(Bytes& output);

public:
    explicit Transport(const CChainParams& params, bool initiator, Bytes& initial, std::shared_ptr<const AuthPolicy> auth);
    const std::string& Peer() const { return m_peer; }
    bool Verified() const { return m_verified; }
    bool Ready() const { return m_state == State::READY; }
    bool HasPartialRecord() const { return !m_partial.empty(); }
    bool Failed() const { return m_state == State::FAILED; }
    bool Expired() const { return std::chrono::steady_clock::now() - m_start > std::chrono::seconds{5}; }

    // Consume at most one handshake flight. Queue output before publishing readiness.
    bool Handshake(Span<const uint8_t>& input, Bytes& output);
    // Once readiness has been published, Send uses only m_send under cs_vSend.
    Bytes Send(Span<const uint8_t> header, Span<const uint8_t> body);
    bool Receive(Span<const uint8_t>& input, Bytes& plaintext);
};
} // namespace pq
#endif
