// Distributed under the MIT software license, see the accompanying file COPYING.
#include <chainparams.h>
#include <consensus/validation.h>
#include <key.h>
#include <pegins.h>
#include <policy/policy.h>
#include <script/hybrid.h>
#include <script/interpreter.h>
#include <script/standard.h>
#include <test/data/mldsa65.json.h>
#include <crypto/mldsa_sign.h>
#include <test/util/setup_common.h>
#include <util/strencodings.h>
#include <validation.h>

#include <boost/test/unit_test.hpp>
#include <chrono>
#include <univalue.h>

#define MLD_CONFIG_PARAMETER_SET 65
#define MLD_CONFIG_NO_RANDOMIZED_API
#define MLD_CONFIG_NO_KEYPAIR_API
#define MLD_CONFIG_NO_SIGN_API
#include <mldsa-native/mldsa/mldsa_native.h>

UniValue read_json(const std::string& jsondata);

namespace {
using Bytes = std::vector<unsigned char>;
struct PQSetup : BasicTestingSetup {
    PQSetup() : BasicTestingSetup(CBaseChainParams::PQTEST) {}
};

struct Spend {
    const uint256 genesis{Params().HashGenesisBlock()};
    const CAsset asset{uint256::ONE};
    CMutableTransaction tx;
    CScript script;
    CScriptWitness witness;
    std::vector<CTxOut> spent;
    PrecomputedTransactionData data{genesis};

    Spend()
    {
        Bytes secret(32), seed(32), rnd(32);
        secret.back() = 7;
        seed.front() = 1;
        CKey key;
        key.Set(secret.begin(), secret.end(), true);
        XOnlyPubKey xonly{key.GetPubKey()};
        auto& w = witness.stack;
        w = {Bytes(xonly.begin(), xonly.end()), Bytes(1952), Bytes(64), Bytes(3309)};
        Bytes sk(MLDSA65_SECRETKEYBYTES);
        BOOST_REQUIRE_EQUAL(test_ml_keypair(w[1].data(), sk.data(), seed.data()), 0);
        const auto h = hybrid::Commitment(genesis, w[0], w[1]);
        script << OP_3 << Bytes(h.begin(), h.end());
        spent.emplace_back(asset, 7777, script);
        tx.vin.emplace_back(COutPoint{uint256::ONE, 2}, CScript{}, 3);
        tx.vout.emplace_back(asset, 7000, CScript{OP_TRUE});
        tx.vout.emplace_back(asset, 777, CScript{});
        data.Init(tx, std::vector<CTxOut>{spent}, false, true);
        const auto digest = hybrid::SignatureHash(data, 0);
        BOOST_REQUIRE(key.SignSchnorr(digest, w[2], nullptr, uint256{}));
        const unsigned char ctx[] = "Reliquiae/PQTest/Spend/v1";
        BOOST_REQUIRE_EQUAL(test_ml_sign(w[3].data(), digest.begin(), 32, ctx, sizeof(ctx) - 1, rnd.data(), sk.data()), 0);
    }

    ScriptError Check(const CScriptWitness& wit, const CScript& output, const CScript& input = {}) const
    {
        ScriptError error;
        MutableTransactionSignatureChecker checker(&tx, 0, spent[0].nValue, data, MissingDataBehavior::FAIL);
        const bool ok = VerifyScript(input, output, &wit, STANDARD_SCRIPT_VERIFY_FLAGS | SCRIPT_VERIFY_HYBRID, checker, &error);
        assert(ok == (error == SCRIPT_ERR_OK));
        return error;
    }
};

std::string ShaHex(const Bytes& data)
{
    uint256 result;
    CSHA256().Write(data.data(), data.size()).Finalize(result.begin());
    return HexStr(result);
}
} // namespace

BOOST_FIXTURE_TEST_SUITE(hybrid_tests, PQSetup)

BOOST_AUTO_TEST_CASE(fixed_peg_contract)
{
    const auto& params = Params().GetConsensus();
    BOOST_CHECK_EQUAL(Params().ParentGenesisBlockHash().GetHex(), "0f9188f13cb7b2c71f2a335e3a4fc328bf5beb436012afca590b1a11466e2206");
    BOOST_CHECK_EQUAL(params.pegged_asset.GetHex(), "7e5e3871e692083e097192d2f4fc58ba9b21061ad75a6f388412d3a846e64452");
    BOOST_CHECK_EQUAL(params.pegin_min_depth, 8);
    BOOST_CHECK_EQUAL(params.fedpegScript.size(), 139U);
    CBlockIndex genesis{Params().GenesisBlock()};
    auto scripts = GetValidFedpegScripts(&genesis, params, true);
    BOOST_REQUIRE_EQUAL(scripts.size(), 1U);
    BOOST_CHECK(scripts[0].first.IsPayToWitnessScriptHash());
    BOOST_CHECK(scripts[0].second == params.fedpegScript);

    const auto claim = CScript() << OP_3 << Bytes(32, 1);
    const auto other = CScript() << OP_3 << Bytes(32, 2);
    BOOST_CHECK(calculate_contract(params.fedpegScript, claim) != calculate_contract(params.fedpegScript, other));
    CScriptWitness witness;
    witness.stack = {Bytes(8, 0), Bytes(32), Bytes(32), Bytes(22), {}, {}};
    witness.stack[0][0] = 1;
    std::string error;
    BOOST_CHECK(!IsValidPeginWitness(witness, scripts, {}, error, false));
    BOOST_CHECK_EQUAL(error, "Expected a positive pqh peg-in.");
    witness.stack[3] = ToByteVector(claim);
    scripts[0].first = CScript() << OP_1 << Bytes(32, 1);
    BOOST_CHECK(!IsValidPeginWitness(witness, scripts, {}, error, false));
    BOOST_CHECK_EQUAL(error, "Invalid pqtest federation program.");
}

BOOST_AUTO_TEST_CASE(hybrid_claim_form)
{
    const auto& asset = Params().GetConsensus().pegged_asset;
    const auto pqh = CScript() << OP_3 << Bytes(32, 2);
    std::vector<CTxOut> spent{{asset, 10000, pqh}};
    CMutableTransaction tx;
    tx.vin.emplace_back(COutPoint{uint256::ONE, 0});
    tx.vin[0].m_is_pegin = true;
    tx.vout.emplace_back(asset, 8000, pqh);
    tx.vout.emplace_back(asset, 2000, CScript{});
    BOOST_CHECK(CheckHybridPeg(CTransaction{tx}, spent));
    tx.vout[0].scriptPubKey = CScript() << OP_0 << Bytes(20, 1);
    BOOST_CHECK(!CheckHybridPeg(CTransaction{tx}, spent));
    tx.vout[0].scriptPubKey = pqh;
    tx.vout.emplace_back(asset, 1, pqh);
    BOOST_CHECK(!CheckHybridPeg(CTransaction{tx}, spent));
    tx.vout.erase(tx.vout.begin());
    tx.vout.back().nAsset = CAsset{uint256::ONE};
    BOOST_CHECK(!CheckHybridPeg(CTransaction{tx}, spent));
    tx.vout.pop_back();
    BOOST_CHECK(!CheckHybridPeg(CTransaction{tx}, spent));
}

BOOST_AUTO_TEST_CASE(hybrid_burn_form)
{
    const auto& asset = Params().GetConsensus().pegged_asset;
    const auto parent = ToByteVector(Params().ParentGenesisBlockHash());
    const auto pqh = CScript() << OP_3 << Bytes(32, 1);
    const auto dest = CScript() << OP_0 << Bytes(20, 2);
    const auto burn = CScript() << OP_RETURN << parent << ToByteVector(dest);
    const CTxOut coin{asset, 5000, pqh};
    CMutableTransaction tx;
    tx.vin.emplace_back(COutPoint{uint256::ONE, 0});
    tx.vin.emplace_back(COutPoint{uint256::ONE, 1});
    tx.vout.emplace_back(asset, 8000, burn);
    tx.vout.emplace_back(asset, 2000, CScript{});
    const auto valid = [&] { return CheckHybridPeg(CTransaction{tx}, {coin, coin}); };
    BOOST_CHECK(valid());
    BOOST_CHECK(!CheckHybridPeg(CTransaction{tx}, {coin, CTxOut{asset, 5000, dest}}));
    BOOST_CHECK(!CheckHybridPeg(CTransaction{tx}, {}));
    tx.vout[0].scriptPubKey << OP_0;
    BOOST_CHECK(!valid());
    tx.vout[0].scriptPubKey = CScript() << OP_RETURN << Bytes(32, 0) << ToByteVector(dest);
    BOOST_CHECK(!valid());
    tx.vout[0].scriptPubKey = CScript() << OP_RETURN << parent << ToByteVector(pqh);
    BOOST_CHECK(!valid());
    tx.vout[0].scriptPubKey = CScript() << OP_RETURN << parent << ToByteVector(CScript() << OP_1 << Bytes(32, 1));
    BOOST_CHECK(valid());
    tx.vout[0].nAsset = CAsset{uint256::ONE};
    BOOST_CHECK(!valid());
    tx.vout[0].nAsset = asset;
    tx.vout[0].nValue = 0;
    BOOST_CHECK(!valid());
    tx.vout[0].nValue = 4000;
    tx.vout.emplace_back(asset, 4000, burn);
    BOOST_CHECK(!valid());
    tx.vout.pop_back();
    tx.vin[0].m_is_pegin = true;
    BOOST_CHECK(!valid());
    tx.vin[0].m_is_pegin = false;
    tx.vin[1].assetIssuance.nAmount = 100;
    BOOST_CHECK(!valid());
}

BOOST_AUTO_TEST_CASE(acvp_mldsa65)
{
    // ACVP-Server 975de31eb83d87039ec88934fdc47d8c312b892d, keyGen group 2,
    // external pure sigGen groups 3 and 15 and external pure sigVer group 3.
    const auto vectors = read_json(std::string(std::begin(json_tests::mldsa65), std::end(json_tests::mldsa65)));
    BOOST_REQUIRE_EQUAL(vectors.size(), 70U);
    for (const auto& test : vectors.getValues()) {
        const auto mode = test["mode"].get_str();
        BOOST_TEST_CONTEXT(mode << " tcId " << test["tcId"].get_int()) {
            auto bytes = [&](const char* field) { return ParseHex(test[field].get_str()); };
            if (mode == "keyGen") {
                Bytes pk(MLDSA65_PUBLICKEYBYTES), sk(MLDSA65_SECRETKEYBYTES);
                const auto seed = bytes("seed");
                BOOST_REQUIRE_EQUAL(seed.size(), 32U);
                BOOST_REQUIRE_EQUAL(test_ml_keypair(pk.data(), sk.data(), seed.data()), 0);
                BOOST_CHECK_EQUAL(ShaHex(pk), test["pkHash"].get_str());
                BOOST_CHECK_EQUAL(ShaHex(sk), test["skHash"].get_str());
                continue;
            }
            const auto ctx = bytes("context"), msg = bytes("message");
            if (mode == "sigGen") {
                const auto sk = bytes("sk"), rnd = bytes("rnd");
                BOOST_REQUIRE_EQUAL(sk.size(), MLDSA65_SECRETKEYBYTES);
                BOOST_REQUIRE_EQUAL(rnd.size(), 32U);
                Bytes sig(MLDSA65_BYTES);
                BOOST_REQUIRE_EQUAL(test_ml_sign(sig.data(), msg.data(), msg.size(), ctx.data(), ctx.size(), rnd.data(), sk.data()), 0);
                BOOST_CHECK_EQUAL(ShaHex(sig), test["sigHash"].get_str());
            } else {
                BOOST_REQUIRE_EQUAL(mode, "sigVer");
                const auto pk = bytes("pk"), sig = bytes("signature");
                BOOST_REQUIRE_EQUAL(pk.size(), MLDSA65_PUBLICKEYBYTES);
                BOOST_REQUIRE_EQUAL(sig.size(), MLDSA65_BYTES);
                const int ret = PQCP_MLDSA_NATIVE_MLDSA65_verify(sig.data(), msg.data(), msg.size(), ctx.data(), ctx.size(), pk.data());
                BOOST_CHECK_EQUAL(ret == 0, test["testPassed"].get_bool());
            }
        }
    }
}

BOOST_AUTO_TEST_CASE(fixed_vectors_and_shape)
{
    Spend s;
    BOOST_CHECK_EQUAL(HexStr(s.script), "532000e339bf72b5aed809a32ae0e1a2271ce88c6d34fdc8a46713e89f2f66156778");
    BOOST_CHECK_EQUAL(HexStr(hybrid::SignatureHash(s.data, 0)), "b17fc9d209ed146185be18b5615bbd67b0fec535b2453f2225efbde509b0751e");
    BOOST_CHECK_EQUAL(GetSerializeSize(s.witness.stack), hybrid::WITNESS_BYTES);
    static_assert(MAX_SCRIPT_ELEMENT_SIZE == 520);
    auto signed_tx = s.tx;
    signed_tx.witness.vtxinwit.resize(1);
    signed_tx.witness.vtxinwit[0].scriptWitness = s.witness;
    signed_tx.witness.vtxoutwit.resize(2);
    const CTransaction complete{signed_tx}, unsigned_tx{s.tx};
    BOOST_CHECK(complete.GetHash() == unsigned_tx.GetHash());
    BOOST_CHECK(complete.GetWitnessHash() != unsigned_tx.GetWitnessHash());
    BOOST_CHECK_EQUAL(GetTransactionWeight(complete) - GetTransactionWeight(unsigned_tx), hybrid::WITNESS_BYTES + 7);
    BOOST_CHECK_EQUAL(s.Check(s.witness, s.script), SCRIPT_ERR_OK);
    const auto& keys = s.witness.stack;
    BOOST_CHECK(hybrid::Commitment(uint256{}, keys[0], keys[1]) != hybrid::Commitment(s.genesis, keys[0], keys[1]));
    // The same pure ML-DSA signature fails with an empty context.
    BOOST_CHECK(PQCP_MLDSA_NATIVE_MLDSA65_verify(keys[3].data(), hybrid::SignatureHash(s.data, 0).begin(),
                                               32, nullptr, 0, keys[1].data()) != 0);
    BOOST_CHECK_EQUAL(s.Check({}, s.script), SCRIPT_ERR_HYBRID_COUNT);
    BOOST_CHECK_EQUAL(s.Check(s.witness, s.script, CScript{OP_0}), SCRIPT_ERR_WITNESS_MALLEATED);
    const auto wrapped = GetScriptForDestination(ScriptHash{s.script});
    BOOST_CHECK_EQUAL(s.Check(s.witness, wrapped, CScript() << Bytes(s.script.begin(), s.script.end())), SCRIPT_ERR_HYBRID_NESTED);
    // Same keys with suite byte 2. There is no suite negotiation or fallback.
    auto h = TaggedHash("Reliquiae/PQTest/Key/v1");
    h << s.genesis << uint8_t{2} << hybrid::POLICY_AND_ALL;
    h.write(AsBytes(Span{keys[0]}));
    h.write(AsBytes(Span{keys[1]}));
    const auto suite2 = ToByteVector(h.GetSHA256());
    BOOST_CHECK_EQUAL(s.Check(s.witness, CScript() << OP_3 << suite2), SCRIPT_ERR_HYBRID_KEY);
    for (int n : {31, 33}) {
        CScript wrong = CScript() << OP_3 << Bytes(n, 1);
        TxoutType type;
        BOOST_CHECK(!IsStandard(wrong, type));
        BOOST_CHECK_EQUAL(s.Check(s.witness, wrong), SCRIPT_ERR_WITNESS_PROGRAM_WRONG_LENGTH);
    }
    auto extra = s.witness;
    extra.stack.push_back({0x50});
    BOOST_CHECK_EQUAL(s.Check(extra, s.script), SCRIPT_ERR_HYBRID_COUNT);
    for (int i = 0; i < 4; ++i) {
        auto w = s.witness;
        w.stack.erase(w.stack.begin() + i);
        BOOST_CHECK_EQUAL(s.Check(w, s.script), SCRIPT_ERR_HYBRID_COUNT);
        w = s.witness;
        w.stack[i].pop_back();
        BOOST_CHECK_EQUAL(s.Check(w, s.script), SCRIPT_ERR_HYBRID_SIZE);
        w.stack[i].insert(w.stack[i].end(), {0, 0});
        BOOST_CHECK_EQUAL(s.Check(w, s.script), SCRIPT_ERR_HYBRID_SIZE);
        w = s.witness;
        w.stack[i][0] ^= 1;
        const ScriptError expected[] = {SCRIPT_ERR_HYBRID_KEY, SCRIPT_ERR_HYBRID_KEY, SCRIPT_ERR_HYBRID_SCHNORR, SCRIPT_ERR_HYBRID_MLDSA};
        BOOST_CHECK_EQUAL(s.Check(w, s.script), expected[i]);
    }
}

BOOST_AUTO_TEST_CASE(all_inputs_outputs_and_proofs)
{
    Spend s;
    auto digest = [](const CMutableTransaction& tx, std::vector<CTxOut> spent, uint32_t index, const uint256& genesis) {
        PrecomputedTransactionData data{genesis};
        data.Init(tx, std::move(spent), false, true);
        return hybrid::SignatureHash(data, index);
    };
    auto& t = s.tx;
    t.witness.vtxinwit.resize(1);
    t.witness.vtxoutwit.resize(2);
    t.witness.vtxinwit[0].scriptWitness = s.witness;
    BOOST_CHECK(digest(t, s.spent, 0, s.genesis) == hybrid::SignatureHash(s.data, 0));
    t.vin.emplace_back(COutPoint{uint256::ONE, 9});
    t.witness.vtxinwit.resize(2);
    s.spent.emplace_back(s.asset, 1111, CScript{OP_TRUE});
    const auto base = digest(t, s.spent, 0, s.genesis);
    BOOST_CHECK(base != digest(t, s.spent, 1, s.genesis));
    BOOST_CHECK(base != digest(t, s.spent, 0, uint256{}));
    auto change = [&](auto mutate) {
        auto tx = t;
        mutate(tx);
        BOOST_CHECK(base != digest(tx, s.spent, 0, s.genesis));
    };
    change([](auto& tx) { ++tx.nVersion; });
    change([](auto& tx) { ++tx.nLockTime; });
    change([](auto& tx) { ++tx.vin[1].prevout.n; });
    change([](auto& tx) { --tx.vin[1].nSequence; });
    change([](auto& tx) { tx.vin[1].m_is_pegin = true; });
    change([](auto& tx) { tx.vin[1].assetIssuance.nAmount = 1; });
    change([](auto& tx) { tx.witness.vtxinwit[1].m_pegin_witness.stack = {{1}}; });
    change([](auto& tx) { tx.witness.vtxinwit[1].vchIssuanceAmountRangeproof = {1}; });
    change([](auto& tx) { tx.witness.vtxinwit[1].vchInflationKeysRangeproof = {1}; });
    change([](auto& tx) { tx.vout[0].scriptPubKey << OP_0; });
    change([](auto& tx) { tx.vout[0].nNonce.vchCommitment = Bytes(33, 2); });
    change([](auto& tx) { tx.vout[0].nAsset = CAsset{}; });
    change([](auto& tx) { tx.vout[1].nValue = 778; });
    change([](auto& tx) { tx.witness.vtxoutwit[0].vchSurjectionproof = {1}; });
    change([](auto& tx) { tx.witness.vtxoutwit[0].vchRangeproof = {1}; });
    for (auto out : {CTxOut{s.asset, 1112, CScript{OP_TRUE}}, CTxOut{CAsset{}, 1111, CScript{OP_TRUE}},
                     CTxOut{s.asset, 1111, CScript{OP_0}}}) {
        BOOST_CHECK(base != digest(t, {s.spent[0], out}, 0, s.genesis));
    }
}

BOOST_AUTO_TEST_CASE(chain_isolation)
{
    CBlockIndex index;
    const auto script = CScript() << OP_3 << Bytes(32, 1);
    const auto flags = GetBlockScriptFlags(&index, Params().GetConsensus());
    BOOST_CHECK(flags & SCRIPT_VERIFY_HYBRID);
    BOOST_CHECK(flags & SCRIPT_VERIFY_WITNESS);
    BOOST_CHECK_EQUAL(Params().GetConsensus().SegwitHeight, 0);
    BOOST_CHECK(Params().GetConsensus().has_parent_chain);
    BOOST_CHECK_EQUAL(Params().GetDefaultPort(), 19432);
    BOOST_CHECK_EQUAL(BaseParams().RPCPort(), 19431);
    BOOST_CHECK_EQUAL(HexStr(Params().MessageStart()), "d3c365a9");
    BOOST_CHECK_EQUAL(Params().Bech32HRP(), "rpq");
    ArgsManager overrides;
    overrides.ForceSetArg("-con_has_parent_chain", "0");
    overrides.ForceSetArg("-fedpegscript", "51");
    overrides.ForceSetArg("-parentgenesisblockhash", "01");
    overrides.ForceSetArg("-peginconfirmationdepth", "0");
    overrides.ForceSetArg("-signblockscript", "00");
    overrides.ForceSetArg("-bech32_hrp", "ert");
    const auto fixed = CreateChainParams(overrides, CBaseChainParams::PQTEST);
    BOOST_CHECK(fixed->HashGenesisBlock() == Params().HashGenesisBlock());
    BOOST_CHECK(fixed->GetConsensus().has_parent_chain);
    BOOST_CHECK(fixed->GetConsensus().fedpegScript == Params().GetConsensus().fedpegScript);
    BOOST_CHECK(fixed->ParentGenesisBlockHash() == Params().ParentGenesisBlockHash());
    BOOST_CHECK_EQUAL(fixed->GetConsensus().pegin_min_depth, 8);
    BOOST_CHECK_EQUAL(BaseParams().MainchainRPCPort(), 18443);
    BOOST_CHECK_EQUAL(fixed->Bech32HRP(), "rpq");
    BOOST_CHECK(!VerifyScript({}, script, nullptr, flags, BaseSignatureChecker()));
    for (const auto& name : {"liquidv1", "liquidv1test", "liquidtestnet", "elementsregtest", "reliquiae", "reliquiae-regtest"}) {
        const auto params = CreateChainParams(ArgsManager{}, name);
        BOOST_CHECK(params->HashGenesisBlock() != Params().HashGenesisBlock());
        BOOST_CHECK(!std::equal(std::begin(params->MessageStart()), std::end(params->MessageStart()), std::begin(Params().MessageStart())));
        BOOST_CHECK(params->GetDefaultPort() != Params().GetDefaultPort());
        BOOST_CHECK(params->Bech32HRP() != Params().Bech32HRP());
        auto other_flags = GetBlockScriptFlags(&index, params->GetConsensus());
        BOOST_CHECK(!(other_flags & SCRIPT_VERIFY_HYBRID));
        BOOST_CHECK(VerifyScript({}, script, nullptr, other_flags, BaseSignatureChecker()));
        ScriptError error;
        BOOST_CHECK(!VerifyScript({}, script, nullptr, STANDARD_SCRIPT_VERIFY_FLAGS, BaseSignatureChecker(), &error));
        BOOST_CHECK_EQUAL(error, SCRIPT_ERR_DISCOURAGE_UPGRADABLE_WITNESS_PROGRAM);
    }
}

BOOST_AUTO_TEST_CASE(verification_batches)
{
    Spend s;
    for (int bad : {-1, 2, 3}) {
        auto w = s.witness;
        if (bad >= 0) w.stack[bad][0] ^= 1;
        const auto expected = bad == -1 ? SCRIPT_ERR_OK : (bad == 2 ? SCRIPT_ERR_HYBRID_SCHNORR : SCRIPT_ERR_HYBRID_MLDSA);
        std::vector<double> timings;
        for (int batch = 0; batch < 21; ++batch) {
            const auto start = std::chrono::steady_clock::now();
            int matches = 0;
            for (int i = 0; i < 64; ++i) matches += s.Check(w, s.script) == expected;
            const auto elapsed = std::chrono::steady_clock::now() - start;
            BOOST_REQUIRE_EQUAL(matches, 64);
            timings.push_back(std::chrono::duration<double, std::micro>(elapsed).count() / 64);
        }
        std::sort(timings.begin(), timings.end());
        BOOST_TEST_MESSAGE(ScriptErrorString(expected) << " median / p95 us per input: " << timings[10] << " / " << timings[19]);
    }
}

BOOST_AUTO_TEST_SUITE_END()
