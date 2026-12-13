// Distributed under the MIT software license, see the accompanying file COPYING.
#include <chainparams.h>
#include <pq_key.h>
#include <script/descriptor.h>
#include <test/util/setup_common.h>
#include <util/strencodings.h>

#include <boost/test/unit_test.hpp>
#include <chrono>
#include <numeric>

#ifdef ENABLE_WALLET
#include <wallet/spend.h>
#endif

namespace {
struct WalletSetup : BasicTestingSetup {
    WalletSetup() : BasicTestingSetup(CBaseChainParams::PQTEST) {}
};

CKey Seed()
{
    pq::Key bytes;
    std::iota(bytes.begin(), bytes.end(), 0);
    CKey seed;
    seed.Set(bytes.begin(), bytes.end(), true);
    return seed;
}
} // namespace

BOOST_FIXTURE_TEST_SUITE(pq_wallet_tests, WalletSetup)

BOOST_AUTO_TEST_CASE(derivation_vectors)
{
    // Independent Python hmac.digest vectors, seed 00..1f, genesis in wire order.
    const CKey seed = Seed();
    const auto& g = Params().HashGenesisBlock();
    const auto first = pq::Derive(seed, g, 0, false, 0);
    const auto other = pq::Derive(seed, g, 7, true, 12345);
    BOOST_CHECK_EQUAL(HexStr(first.schnorr), "dae99201f30b6a4c9bf724f8bc19730da43869b4bd955862920b34e3d6f0d179");
    BOOST_CHECK_EQUAL(HexStr(first.ml_seed), "09a8cd7c6b038b2034bdd23557cb8b450058ddca0621b564583aa96aee173228");
    BOOST_CHECK_EQUAL(HexStr(other.schnorr), "dc0156773b472d2501d4034970efd51a40951854126ab6158c0ad93029f04128");
    BOOST_CHECK_EQUAL(HexStr(other.ml_seed), "65715c6a316719d47a6de2710ec1b4bccd8cab13cf314d2901fabfa0bf60dbe5");
    BOOST_CHECK(first.ml_seed != pq::Derive(seed, g, 0, true, 0).ml_seed);
    BOOST_CHECK(first.ml_seed != pq::Derive(seed, g, 1, false, 0).ml_seed);
    BOOST_CHECK(first.ml_seed != pq::Derive(seed, g, 0, false, 1).ml_seed);
    BOOST_CHECK(first.ml_seed != pq::Derive(seed, uint256{}, 0, false, 0).ml_seed);
    BOOST_CHECK_THROW(pq::Derive(seed, g, 0, false, 0x80000000), std::invalid_argument);
    BOOST_CHECK_THROW(pq::Derive(seed, g, 0x80000000, false, 0), std::invalid_argument);
}

BOOST_AUTO_TEST_CASE(descriptor_round_trip)
{
    FlatSigningProvider root, empty;
    const auto seed = Seed();
    const auto id = seed.GetPubKey().GetID();
    root.keys[id] = seed;
    const std::string prefix = "pqh(" + id.GetHex();
    std::string error;
    for (const auto& suffix : {"/2'/*')", "/0/*')", "/0'/*)", "/0'/*')junk", "/0'/1')", "/0'/*')#12345678"}) {
        BOOST_CHECK(!Parse(prefix + suffix, empty, error));
    }
    for (bool change : {false, true}) {
        const auto text = prefix + (change ? "/1'/*')" : "/0'/*')");
        const auto checked = text + "#" + GetDescriptorChecksum(text);
        auto desc = Parse(checked, empty, error, true);
        BOOST_REQUIRE_MESSAGE(desc, error);
        BOOST_CHECK_EQUAL(desc->ToString(), checked);
        BOOST_CHECK(desc->IsRange() && desc->IsSolvable() && desc->GetOutputType() == OutputType::BECH32M);
        BOOST_CHECK(!desc->ToPrivateString(root, error));
        FlatSigningProvider pub, restored;
        DescriptorCache cache;
        std::vector<CScript> scripts;
        BOOST_CHECK(!desc->Expand(4, empty, scripts, pub, &cache));
        BOOST_CHECK(!desc->Expand(-1, root, scripts, pub, &cache));
        BOOST_REQUIRE(desc->Expand(4, root, scripts, pub, &cache));
        const CScript script = pq::SpendScript(pq::Derive(seed, Params().HashGenesisBlock(), 0, change, 4), Params().HashGenesisBlock());
        BOOST_REQUIRE(scripts.size() == 1 && scripts[0] == script);
        BOOST_CHECK(pub.HasHybrid(script) && !pub.GetHybridKey(script));
        BOOST_CHECK(!desc->ExpandFromCache(5, cache, scripts, restored));
        BOOST_REQUIRE(desc->ExpandFromCache(4, cache, scripts, restored));
        BOOST_CHECK(scripts[0] == script && !restored.GetHybridKey(script));
        desc->ExpandPrivate(4, root, restored);
        BOOST_REQUIRE(restored.GetHybridKey(script));
        const auto witness = pq::SpendWitness(restored.GetHybridKey(script), uint256::ONE);
        BOOST_CHECK_EQUAL(GetSerializeSize(witness.stack, PROTOCOL_VERSION), hybrid::WITNESS_BYTES);
        BOOST_CHECK_EQUAL(GetSerializeSize(pq::SpendWitness().stack, PROTOCOL_VERSION), hybrid::WITNESS_BYTES);
#ifdef ENABLE_WALLET
        BOOST_CHECK_EQUAL(wallet::CalculateMaximumSignedInputSize(CTxOut(CAsset{uint256::ONE}, 10000, script), &pub, false), 1384);
#endif
    }
}

BOOST_FIXTURE_TEST_CASE(non_pqtest, BasicTestingSetup)
{
    FlatSigningProvider out;
    std::string error;
    BOOST_CHECK(!Parse("pqh(" + Seed().GetPubKey().GetID().GetHex() + "/0'/*')", out, error));
}

BOOST_AUTO_TEST_CASE(spend_timing)
{
    using Clock = std::chrono::steady_clock;
    const auto key = pq::Derive(Seed(), Params().HashGenesisBlock(), 0, false, 0);
    std::vector<double> samples;
    for (int j = 0; j < 21; ++j) {
        const auto start = Clock::now();
        for (int k = 0; k < 64; ++k) {
            if (pq::SpendWitness(&key, uint256::ONE).IsNull()) BOOST_FAIL("signing failed");
        }
        samples.push_back(std::chrono::duration<double, std::micro>(Clock::now() - start).count() / 64);
    }
    BOOST_REQUIRE_EQUAL(samples.size(), 21U);
    std::sort(samples.begin(), samples.end());
    BOOST_TEST_MESSAGE("Spend witness microseconds median " << samples[10] << " p95 " << samples[19]);
}
BOOST_AUTO_TEST_SUITE_END()
