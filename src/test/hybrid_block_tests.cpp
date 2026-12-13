// Distributed under the MIT software license, see the accompanying file COPYING.
#include <block_proof.h>
#include <chainparams.h>
#include <consensus/hybrid_block.h>
#include <consensus/validation.h>
#include <dynafed.h>
#include <key.h>
#include <pegins.h>
#include <script/hybrid.h>
#include <script/standard.h>
#include <streams.h>
#include <crypto/mldsa_sign.h>
#include <test/util/setup_common.h>
#include <util/strencodings.h>

#include <boost/test/unit_test.hpp>
#include <chrono>

namespace {
using Bytes = std::vector<unsigned char>;
using Stack = std::vector<Bytes>;

struct BlockSetup : BasicTestingSetup {
    const Consensus::Params& params{Params().GetConsensus()};
    CBlockHeader header;

    BlockSetup() : BasicTestingSetup(CBaseChainParams::PQTEST)
    {
        CBlockIndex genesis{Params().GenesisBlock()};
        header.nVersion = 4;
        header.hashPrevBlock = params.hashGenesisBlock;
        header.hashMerkleRoot = uint256::ONE;
        header.nTime = 1296688603;
        header.block_height = 1;
        header.m_dynafed_params.m_current = ComputeNextBlockCurrentParameters(&genesis, params);
    }

    uint256 Digest(const CBlockHeader& h) const
    {
        return hybrid_block::SignatureHash(h, params.hashGenesisBlock, params.block_federation->chain_id);
    }

    Stack Sign(uint8_t bitmap, const uint256& digest) const
    {
        Stack stack{{bitmap}};
        for (uint8_t i = 0; i < 5; ++i) {
            if (!(bitmap & (1U << i))) continue;
            Bytes secret(32), seed(32), rnd(32), pk(hybrid::ML_PUBLIC_BYTES), sk(4032);
            secret.back() = 20 + i;
            seed.front() = 100 + i;
            CKey key;
            key.Set(secret.begin(), secret.end(), true);
            BOOST_REQUIRE_EQUAL(test_ml_keypair(pk.data(), sk.data(), seed.data()), 0);
            if (i < 4) {
                const auto& member = params.block_federation->signers[i];
                BOOST_CHECK(member.xonly == ToByteVector(XOnlyPubKey{key.GetPubKey()}));
                BOOST_CHECK(pk == member.mlpk);
            }
            Bytes schnorr(64), ml(hybrid::ML_SIGNATURE_BYTES);
            const uint8_t ctx[] = "Reliquiae/PQTest/Block/v1";
            BOOST_REQUIRE(key.SignSchnorr(digest, schnorr, nullptr, uint256{}));
            BOOST_REQUIRE_EQUAL(test_ml_sign(ml.data(), digest.begin(), digest.size(), ctx, sizeof(ctx) - 1, rnd.data(), sk.data()), 0);
            stack.push_back(std::move(schnorr));
            stack.push_back(std::move(ml));
        }
        return stack;
    }

    bool Check(const Stack& stack) const
    {
        auto candidate = header;
        candidate.m_signblock_witness.stack = stack;
        return CheckProof(candidate, params);
    }
};
} // namespace

BOOST_FIXTURE_TEST_SUITE(hybrid_block_tests, BlockSetup)

BOOST_AUTO_TEST_CASE(roster_commitment)
{
    const auto& roster = *params.block_federation;
    const auto root = hybrid_block::Commitment(roster);
    BOOST_REQUIRE(root);
    BOOST_CHECK_EQUAL(HexStr(*root), "060d1134410bc42c9b93714840c15794d5f63dc69bbba18252eedf9d7b106432");
    BOOST_CHECK(params.signblockscript == (CScript() << OP_RETURN << ToByteVector(*root)));
    BOOST_CHECK_EQUAL(roster.threshold, 3);
    BOOST_CHECK_EQUAL(roster.signers.size(), 4U);
    BOOST_CHECK(!params.has_parent_chain);
    std::string error;
    BOOST_CHECK(!IsValidPeginWitness({}, {}, {}, error, false));
    BOOST_CHECK_EQUAL(error, "Parent chain is not enabled on this network.");
    BOOST_CHECK(params.first_extension_space.empty());
    for (auto field : {&Consensus::BlockSigner::xonly, &Consensus::BlockSigner::mlpk}) {
        auto changed = roster;
        std::swap(changed.signers[0].*field, changed.signers[1].*field);
        BOOST_CHECK(hybrid_block::Commitment(changed) != root);
        changed.signers[1].*field = changed.signers[0].*field;
        BOOST_CHECK(!hybrid_block::Commitment(changed));
        (changed.signers[1].*field).pop_back();
        BOOST_CHECK(!hybrid_block::Commitment(changed));
    }
    auto changed = roster;
    std::swap(changed.signers[0], changed.signers[1]);
    BOOST_CHECK(hybrid_block::Commitment(changed) != root);
    changed = roster;
    changed.threshold = 2;
    BOOST_CHECK(hybrid_block::Commitment(changed) != root);
    changed.threshold = 0;
    BOOST_CHECK(!hybrid_block::Commitment(changed));
    changed.threshold = 5;
    BOOST_CHECK(!hybrid_block::Commitment(changed));
}

BOOST_AUTO_TEST_CASE(unsigned_header_digest)
{
    const auto digest = Digest(header);
    BOOST_CHECK_EQUAL(HexStr(digest), "e9b6a5f337f8ceae86ff84482f33b53c56949ce2c09ba590fe1b76a2d4f0990b");
    BOOST_CHECK(digest != hybrid_block::SignatureHash(header, {}, CBaseChainParams::PQTEST));
    BOOST_CHECK(digest != hybrid_block::SignatureHash(header, params.hashGenesisBlock, "elementsregtest"));
    header.m_signblock_witness.stack = Sign(7, digest);
    BOOST_CHECK(digest == Digest(header));
    BOOST_REQUIRE(CheckProof(header, params));
    auto change = [&](auto mutate) {
        auto h = header;
        mutate(h);
        BOOST_CHECK(digest != Digest(h));
        BOOST_CHECK(!CheckProof(h, params));
    };
    change([](auto& h) { ++h.nVersion; });
    change([](auto& h) { ++h.nTime; });
    change([](auto& h) { ++h.block_height; });
    change([](auto& h) { h.hashPrevBlock.SetNull(); });
    change([](auto& h) { h.hashMerkleRoot.SetNull(); });
    change([](auto& h) { ++h.m_dynafed_params.m_current.m_signblock_witness_limit; });
    change([](auto& h) { h.m_dynafed_params.m_current.m_signblockscript[2] ^= 1; });
    change([](auto& h) { h.m_dynafed_params.m_current.m_fedpegscript << OP_TRUE; });
    change([](auto& h) { h.m_dynafed_params.m_proposed = h.m_dynafed_params.m_current; });
    change([](auto& h) { h.m_dynafed_params.SetNull(); });
    auto other = params;
    other.block_federation->signers[3].mlpk[0] ^= 1; // Even an unused slot is committed.
    BOOST_CHECK(!CheckProof(header, other));
}

BOOST_AUTO_TEST_CASE(exact_quorum_and_pairs)
{
    const auto digest = Digest(header);
    for (uint8_t mask = 0; mask < 16; ++mask) {
        const bool valid = mask == 7 || mask == 11 || mask == 13 || mask == 14;
        BOOST_CHECK_EQUAL(Check(Sign(mask, digest)), valid);
    }
    const auto good = Sign(7, digest);
    BOOST_CHECK(!Check({}));
    BOOST_CHECK(!Check({good[0], good[1], good[3], good[5]}));
    BOOST_CHECK(!Check({good[0], good[2], good[4], good[6]}));
    BOOST_CHECK(!Check(Sign(7, uint256{})));
    auto unknown = Sign(19, digest);
    BOOST_CHECK(!Check(unknown));
    unknown[0] = {7};
    BOOST_CHECK(!Check(unknown));
    auto bad = good;
    bad[3] = good[1];
    bad[4] = good[2];
    BOOST_CHECK(!Check(bad));
    bad = good;
    std::swap(bad[2], bad[4]);
    BOOST_CHECK(!Check(bad));
    std::swap(bad[1], bad[3]);
    BOOST_CHECK(!Check(bad));
    for (unsigned mask = 0; mask < 256; ++mask) {
        bad = good;
        bad[0][0] = mask;
        BOOST_CHECK_EQUAL(Check(bad), mask == 7);
    }
    for (size_t i = 0; i < good.size(); ++i) {
        bad = good;
        bad.erase(bad.begin() + i);
        BOOST_CHECK(!Check(bad));
        bad = good;
        bad[i].pop_back();
        BOOST_CHECK(!Check(bad));
        bad[i].insert(bad[i].end(), {0, 0});
        BOOST_CHECK(!Check(bad));
        bad = good;
        bad[i][0] ^= 1;
        BOOST_CHECK(!Check(bad));
    }
    bad = good;
    bad.emplace_back();
    BOOST_CHECK(!Check(bad));
}

BOOST_AUTO_TEST_CASE(header_limits_and_encoding)
{
    header.m_signblock_witness.stack = Sign(13, Digest(header));
    BOOST_CHECK_EQUAL(header.m_signblock_witness.GetSerializedSize(), PQTEST_WITNESS_BYTES);
    BOOST_CHECK_EQUAL(GetSerializeSize(header), 10289U);
    BOOST_CHECK_EQUAL(GetSerializeSize(header, SERIALIZE_TRANSACTION_NO_WITNESS), 155U);
    CBlock block{header};
    BOOST_CHECK(CheckProof(block.GetBlockHeader(), params));
    const auto weight = GetBlockWeight(block);
    block.m_signblock_witness.stack.clear();
    BOOST_CHECK_EQUAL(weight - GetBlockWeight(block), PQTEST_WITNESS_BYTES - 1);
    CDataStream wire(SER_NETWORK, PROTOCOL_VERSION);
    wire << header;
    CBlockHeader parsed;
    wire >> parsed;
    BOOST_CHECK(CheckProof(parsed, params));
    // Keep the entire valid suffix. The count and length have non-minimal
    // CompactSize encodings, so a permissive decoder would accept them.
    for (const auto offset : {155U, 156U, 158U}) {
        CDataStream original(SER_NETWORK, PROTOCOL_VERSION);
        original << header;
        CDataStream malformed(SER_NETWORK, PROTOCOL_VERSION);
        malformed.write({original.data(), offset});
        malformed << uint8_t{253} << static_cast<uint16_t>(original[offset]);
        malformed.write({original.data() + offset + 1, original.size() - offset - 1});
        BOOST_CHECK_THROW(malformed >> parsed, std::ios_base::failure);
    }
}

BOOST_AUTO_TEST_CASE(other_chains)
{
    // All non-pqtest factories retain the pre-existing verification paths.
    for (const auto& name : {"main", "test", "signet", "regtest", "liquidv1", "liquidv1test",
                             "liquidtestnet", "elementsregtest", "reliquiae", "reliquiae-regtest"}) {
        const auto chain = CreateChainParams(ArgsManager{}, name);
        const auto& other = chain->GetConsensus();
        BOOST_CHECK(!other.block_federation);
        if (!g_signed_blocks) {
            BOOST_CHECK(CheckProof(chain->GenesisBlock(), other));
        } else {
            auto h = header;
            const CScript allow{OP_TRUE};
            h.m_dynafed_params.m_current = DynaFedParamEntry(GetScriptForDestination(WitnessV0ScriptHash(allow)), 74, uint256{});
            h.m_signblock_witness.stack = {{OP_TRUE}};
            BOOST_CHECK(CheckProof(h, other));
            BOOST_CHECK(!CheckProof(h, params));
            h.m_signblock_witness.stack.clear();
            BOOST_CHECK(!CheckProof(h, other));
        }
    }
}

BOOST_AUTO_TEST_CASE(verification_batches)
{
    const auto good = Sign(7, Digest(header));
    for (size_t corrupt : {0, 1, 6}) {
        header.m_signblock_witness.stack = good;
        if (corrupt) header.m_signblock_witness.stack[corrupt][0] ^= 1;
        std::vector<double> timings;
        for (int batch = 0; batch < 21; ++batch) {
            int matches = 0;
            const auto start = std::chrono::steady_clock::now();
            for (int i = 0; i < 64; ++i) matches += CheckProof(header, params) == (corrupt == 0);
            const auto elapsed = std::chrono::steady_clock::now() - start;
            BOOST_REQUIRE_EQUAL(matches, 64);
            timings.push_back(std::chrono::duration<double, std::micro>(elapsed).count() / 64);
        }
        std::sort(timings.begin(), timings.end());
        BOOST_TEST_MESSAGE("corrupt item (0 = valid) " << corrupt << " median / p95 us per header " << timings[10] << " / " << timings[19]);
    }
}

BOOST_AUTO_TEST_SUITE_END()
