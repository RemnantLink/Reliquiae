// Distributed under the MIT software license, see the accompanying file COPYING.
#include <chainparams.h>
#include <crypto/mlkem.h>
#include <crypto/sha256.h>
#include <pq_transport.h>
#include <pq_auth.h>
#include <util/system.h>
#include <test/data/xwing.json.h>
#include <test/util/setup_common.h>
#include <util/strencodings.h>

#include <boost/test/unit_test.hpp>
#include <numeric>
#include <univalue.h>

UniValue read_json(const std::string& jsondata);

namespace {
using namespace pq;
struct TransportSetup : BasicTestingSetup {
    TransportSetup() : BasicTestingSetup(CBaseChainParams::PQTEST) {}
};

std::shared_ptr<AuthPolicy> Member(const std::string& slot)
{
    ArgsManager args;
    args.ForceSetArg("-pqmember", slot);
    return std::make_shared<AuthPolicy>(Params(), args);
}

struct Pair {
    Bytes hello, reply, finished, empty;
    Transport i, r;
    Pair(std::shared_ptr<AuthPolicy> a = Member("0"), std::shared_ptr<AuthPolicy> b = Member("1"))
        : i{Params(), true, hello, a}, r{Params(), false, empty, b} {}

    static bool Feed(Transport& peer, Span<const uint8_t> data, Bytes& out)
    {
        return peer.Handshake(data, out) && data.empty();
    }
    bool Connect()
    {
        return Feed(r, hello, reply) && Feed(i, reply, finished) && Feed(r, finished, empty)
            && i.Ready() && r.Ready();
    }
};
} // namespace

BOOST_FIXTURE_TEST_SUITE(pq_transport_tests, TransportSetup)

BOOST_AUTO_TEST_CASE(mlkem768_kat)
{
    // Reproduce test/src/gen_KAT.c from mlkem-native v2.1.0, including
    // its initial SHAKE step and exact LF-terminated lower-case text.
    CSHA256 hash;
    auto emit = [&](const std::string& name, const auto& data) {
        const auto line = name + " = " + HexStr(data) + "\n";
        hash.Write(reinterpret_cast<const uint8_t*>(line.data()), line.size());
    };
    Bytes pk(1184), sk(2400), ct(1088), ss(32), dec(32), seed(64), coins(96), next(96);
    std::iota(seed.begin(), seed.end(), 32);
    pq768_shake256(coins.data(), coins.size(), seed.data(), seed.size());
    for (int j = 0; j < 100; ++j) {
        pq768_shake256(next.data(), next.size(), coins.data(), coins.size());
        coins.swap(next);
        BOOST_REQUIRE_EQUAL(pq768_keypair_derand(pk.data(), sk.data(), coins.data()), 0);
        BOOST_REQUIRE_EQUAL(pq768_enc_derand(ct.data(), ss.data(), pk.data(), coins.data() + 64), 0);
        BOOST_REQUIRE_EQUAL(pq768_dec(dec.data(), ct.data(), sk.data()), 0);
        BOOST_REQUIRE(ss == dec);
        emit("pk", pk);
        emit("sk", sk);
        emit("ct", ct);
        emit("ss", ss);
    }
    uint8_t digest[32];
    hash.Finalize(digest);
    BOOST_CHECK_EQUAL(HexStr(digest), "8cff42556667edbd0fec7d0b2666d7710d80db71b684f8b4852a37ece2a4c844");
}

BOOST_AUTO_TEST_CASE(xwing_draft_11)
{
    const auto vectors = read_json(std::string(std::begin(json_tests::xwing), std::end(json_tests::xwing)));
    BOOST_REQUIRE_EQUAL(vectors.size(), 3U);
    for (const auto& v : vectors.getValues()) {
        Key seed, shared, dec;
        Secret<64> coins;
        XWingKey priv;
        PublicKey pk;
        Ciphertext ct;
        const auto s = ParseHex(v["seed"].get_str());
        const auto e = ParseHex(v["eseed"].get_str());
        BOOST_REQUIRE_EQUAL(s.size(), seed.size());
        BOOST_REQUIRE_EQUAL(e.size(), coins.size());
        std::copy(s.begin(), s.end(), seed.begin());
        std::copy(e.begin(), e.end(), coins.begin());
        BOOST_REQUIRE(priv.Generate(seed, pk));
        BOOST_CHECK_EQUAL(HexStr(pk), v["pk"].get_str());
        BOOST_REQUIRE(Encapsulate(pk, coins, ct, shared));
        BOOST_CHECK_EQUAL(HexStr(ct), v["ct"].get_str());
        BOOST_REQUIRE(priv.Decapsulate(ct, dec));
        BOOST_CHECK_EQUAL(HexStr(shared), v["ss"].get_str());
        BOOST_CHECK(shared == dec);
        ct[0] ^= 1;
        BOOST_REQUIRE(priv.Decapsulate(ct, dec));
        BOOST_CHECK(shared != dec);
    }
}

BOOST_AUTO_TEST_CASE(schedule_binding)
{
    // Independent SHA3-256 and OpenSSL HKDF vectors.
    Key ml, x, cx, px, shared;
    std::iota(ml.begin(), ml.end(), 0);
    std::iota(x.begin(), x.end(), 32);
    std::iota(cx.begin(), cx.end(), 64);
    std::iota(px.begin(), px.end(), 96);
    Combine(ml, x, cx, px, shared);
    Bytes hello(1275, 0xa1), reply(1179, 0xb2);
    const Schedule keys{shared, hello, reply};
    BOOST_CHECK_EQUAL(HexStr(shared), "0acca09f2fb739bc89668dbcd01ae5aebf9b72c6fe013297e3baa96854468491");
    BOOST_CHECK_EQUAL(HexStr(keys.i_finished), "ea9e37510abcbc6034b0dfb0d38f990e824bec2665add8699d6f558f79cf8d1c");
    BOOST_CHECK_EQUAL(HexStr(keys.r_finished), "15d5b2ee533a6965ee02372412cc1f483c3c6df70ec9e754988f308bb14a5df6");
    BOOST_CHECK_EQUAL(HexStr(keys.i_send), "a7125a0d43803b50aebcc7321f8754c2a5008fd74bb94ac41c574851d1bee548");
    BOOST_CHECK_EQUAL(HexStr(keys.r_send), "4e5e44d7132ac9f123a4e98daa3a74d0a6b074836bae54bd6a261190420e645c");
    BOOST_CHECK_EQUAL(HexStr(keys.session), "948ba655e606320817d9391de48e71fc2d990b07732eedfddaa86ba71c024677");
    // Independent OpenSSL ChaCha20 and Poly1305 records at both epoch starts.
    Direction dir{keys.i_send, keys.session};
    BOOST_CHECK_EQUAL(HexStr(dir.Seal({}, Bytes{42})), "25e0ebd90c3254bad5f7e7e5a7fe2de5b0a18569");
    for (size_t j = 1; j < Direction::REKEY_INTERVAL; ++j) dir.Seal({}, Bytes{42});
    BOOST_CHECK_EQUAL(HexStr(dir.Seal({}, Bytes{42})), "6cc7d14623ddccad29bf279b59998d56e532a78a");
    auto changed = [&] {
        Combine(ml, x, cx, px, shared);
        const Schedule other{shared, hello, reply};
        return other.i_send != keys.i_send && other.r_send != keys.r_send &&
               other.i_finished != keys.i_finished && other.r_finished != keys.r_finished;
    };
    for (Key* k : {&ml, &x, &cx, &px}) {
        k->front() ^= 1;
        BOOST_CHECK(changed());
        k->front() ^= 1;
    }
    for (auto* message : {&hello, &reply}) {
        for (auto& b : *message) {
            b ^= 1;
            BOOST_REQUIRE(changed());
            b ^= 1;
        }
    }
}

BOOST_AUTO_TEST_CASE(refuse_downgrade_and_malformed)
{
    for (const auto& attempt : {Bytes{0xd3, 0xc2, 0x65, 0xa9}, Bytes(64, 0x75)}) {
        Pair p;
        BOOST_CHECK(!Pair::Feed(p.r, attempt, p.reply));
        BOOST_CHECK(!Pair::Feed(p.i, attempt, p.finished));
        BOOST_CHECK(p.reply.empty() && p.finished.empty());
    }
    for (size_t pos : {0, 4, 5, 6, 10, 42}) {
        Pair p;
        p.hello[pos] ^= 1;
        BOOST_CHECK(!Pair::Feed(p.r, p.hello, p.reply));
        BOOST_CHECK(p.r.Failed() && p.reply.empty());
    }
    for (int bad = 0; bad < 4; ++bad) {
        Pair p;
        if (bad == 0) p.hello[59] = p.hello[60] = 0xff; // noncanonical ML-KEM key
        if (bad == 1) std::fill_n(p.hello.end() - 32, 32, 0);
        if (bad == 2) p.hello.back() |= 0x80;
        if (bad == 3) {
            std::fill_n(p.hello.end() - 32, 32, 0xff);
            p.hello.back() = 0x7f;
        }
        BOOST_CHECK(!Pair::Feed(p.r, p.hello, p.reply));
        BOOST_CHECK(p.reply.empty());
    }
    for (size_t pos : {4, 5, 42, 43, 59, 1147, 1179}) {
        Pair p;
        BOOST_REQUIRE(Pair::Feed(p.r, p.hello, p.reply));
        p.reply[pos] ^= 1;
        BOOST_CHECK(!Pair::Feed(p.i, p.reply, p.finished));
        BOOST_CHECK(!p.i.Ready() && p.finished.empty());
    }
    Pair p;
    BOOST_REQUIRE(Pair::Feed(p.r, p.hello, p.reply));
    BOOST_CHECK(!p.r.Ready());
    BOOST_CHECK(p.r.Send({}, Bytes{42}).empty());
    BOOST_CHECK(!Pair::Feed(p.r, Span{p.reply}.last(5408), p.empty)); // reflection
    Pair fresh;
    BOOST_REQUIRE(Pair::Feed(fresh.r, p.hello, fresh.reply));
    BOOST_CHECK(fresh.reply != p.reply);
    BOOST_REQUIRE(Pair::Feed(p.i, p.reply, p.finished));
    BOOST_CHECK(!Pair::Feed(fresh.r, p.finished, fresh.empty)); // replay
}

BOOST_AUTO_TEST_CASE(fragmentation_and_records)
{
    Pair p;
    auto fragments = [](Transport& peer, const Bytes& flight, Bytes& out) {
        for (const auto& b : flight) {
            if (peer.Ready() || !out.empty() || !Pair::Feed(peer, {&b, 1}, out)) return false;
        }
        return true;
    };
    BOOST_REQUIRE(fragments(p.r, p.hello, p.reply));
    BOOST_REQUIRE(fragments(p.i, p.reply, p.finished));
    BOOST_REQUIRE(fragments(p.r, p.finished, p.empty));
    BOOST_REQUIRE(p.i.Ready() && p.r.Ready());
    BOOST_CHECK_EQUAL(p.hello.size(), 1275U);
    BOOST_CHECK_EQUAL(p.reply.size(), 6587U);
    BOOST_CHECK_EQUAL(p.finished.size(), 5408U);

    Bytes header(24, 0x3c), body(140000, 0x21), decoded;
    auto wire = p.i.Send(header, body);
    BOOST_CHECK_EQUAL(wire.size(), header.size() + body.size() + 3 * 19);
    BOOST_CHECK(std::search(wire.begin(), wire.end(), header.begin(), header.end()) == wire.end());
    Span<const uint8_t> input{wire};
    while (!input.empty()) {
        auto part = input.first(std::min<size_t>(input.size(), 307));
        input = input.subspan(part.size());
        while (!part.empty()) {
            Bytes plain;
            BOOST_REQUIRE(p.r.Receive(part, plain));
            decoded.insert(decoded.end(), plain.begin(), plain.end());
        }
    }
    header.insert(header.end(), body.begin(), body.end());
    BOOST_CHECK(decoded == header);

    Bytes previous;
    for (size_t j = 0; j < Direction::REKEY_INTERVAL + 1; ++j) {
        Bytes plain;
        const Bytes record = p.r.Send({}, Bytes{42});
        if (j == 0) previous = record;
        if (j == Direction::REKEY_INTERVAL) BOOST_CHECK(previous != record);
        input = record;
        BOOST_REQUIRE(p.i.Receive(input, plain) && plain == Bytes{42});
    }
    wire = p.i.Send({}, Bytes{1, 2, 3});
    wire.back() ^= 1;
    input = wire;
    BOOST_CHECK(!p.r.Receive(input, p.empty));
    BOOST_CHECK(p.empty.empty());
}

BOOST_AUTO_TEST_CASE(record_replay_and_length)
{
    Pair p;
    BOOST_REQUIRE(p.Connect());
    const Bytes wire = p.i.Send({}, Bytes{42});
    Span<const uint8_t> input{wire};
    BOOST_REQUIRE(p.r.Receive(input, p.empty));
    Bytes replay = wire, plain;
    // Even if the new header mask decodes to a longer frame, force tag verification.
    replay.resize(Direction::MAX_CHUNK + 19);
    input = replay;
    BOOST_CHECK(!p.r.Receive(input, plain));
    BOOST_CHECK(plain.empty());
    auto bad = p.r.Send({}, Bytes{42});
    bad[2] ^= 0x80;
    input = bad;
    BOOST_CHECK(!p.i.Receive(input, plain));
    BOOST_CHECK(plain.empty());
}

BOOST_AUTO_TEST_CASE(identity_proof)
{
    auto a = Member("0"), b = Member("1");
    uint256 transcript{uint256S("a5")};
    Bytes proof(PROOF_SIZE);
    BOOST_REQUIRE(a->Prove(transcript, 1, proof));
    std::string peer;
    bool verified{false};
    auto check = [&] { return b->Check(transcript, 1, proof, peer, verified); };
    BOOST_REQUIRE(check() && verified && peer == a->identity);
    BOOST_CHECK(!b->Check(transcript, 2, proof, peer, verified));
    BOOST_CHECK(!b->Check(uint256{}, 1, proof, peer, verified));
    b->roster.begin()[0] ^= 1;
    BOOST_CHECK(!check());
    b->roster.begin()[0] ^= 1;
    BOOST_CHECK(!a->Check(transcript, 1, proof, peer, verified));
    for (size_t pos : {size_t{0}, size_t{32}, PUBLIC_SIZE, PUBLIC_SIZE + 64}) {
        proof[pos] ^= 1;
        BOOST_CHECK(!check());
        proof[pos] ^= 1;
    }
    b->pins.insert(Member("2")->identity);
    BOOST_CHECK(check() && verified); // Members keep the roster when pins are added.
    b->members.clear();
    BOOST_CHECK(!check()); // Neither roster nor pinned.
    b->pins.insert(a->identity);
    BOOST_CHECK(check() && verified); // A member accepts an operator-pinned relay.
    b->member = false;
    b->pins.erase(a->identity);
    BOOST_CHECK(!check()); // Pins stay exclusive on a non-member.
    b->pins.insert(a->identity);
    BOOST_CHECK(check() && verified);
    b->pins.clear();
    BOOST_CHECK(check() && !verified);
    b->require = true;
    BOOST_CHECK(!check());
    proof.pop_back();
    BOOST_CHECK(!check());
}

BOOST_AUTO_TEST_CASE(anonymous_policy)
{
    ArgsManager args;
    args.ForceSetArg("-pqidentity", "0");
    auto relay = std::make_shared<AuthPolicy>(Params(), args);
    Pair public_pair{relay, relay};
    BOOST_REQUIRE(public_pair.Connect());
    BOOST_CHECK(!public_pair.i.Verified() && public_pair.i.Peer().empty());
    BOOST_CHECK(!public_pair.r.Verified() && public_pair.r.Peer().empty());
    Pair federation{relay, Member("1")};
    BOOST_CHECK(!federation.Connect());
    relay->require = true;
    Pair strict{relay, relay};
    BOOST_CHECK(!strict.Connect());
    relay->require = false;
    relay->pins.insert(Member("2")->identity);
    Pair pinned{relay, relay};
    BOOST_CHECK(!pinned.Connect());
}

BOOST_AUTO_TEST_CASE(handshake_timing)
{
    using Clock = std::chrono::steady_clock;
    auto a = Member("0"), b = Member("1");
    std::vector<double> samples;
    for (int j = 0; j < 21; ++j) {
        const auto start = Clock::now();
        for (int k = 0; k < 64; ++k) {
            Pair pair{a, b};
            if (!pair.Connect()) BOOST_FAIL("handshake failed");
        }
        samples.push_back(std::chrono::duration<double, std::micro>(Clock::now() - start).count() / 64);
    }
    BOOST_REQUIRE_EQUAL(samples.size(), 21U);
    std::sort(samples.begin(), samples.end());
    BOOST_TEST_MESSAGE("Both peers, microseconds per handshake median " << samples[10] << " p95 " << samples[19]);
}
BOOST_AUTO_TEST_SUITE_END()
