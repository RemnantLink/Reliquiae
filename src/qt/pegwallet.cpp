// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <qt/pegwallet.h>
#include <qt/walletmodel.h>

#include <chainparams.h>
#include <chainparamsbase.h>
#include <consensus/consensus.h>
#include <core_io.h>
#include <interfaces/node.h>
#include <key_io.h>
#include <mainchainrpc.h>
#include <pegins.h>
#include <rpc/util.h>
#include <script/hybrid.h>
#include <streams.h>
#include <util/system.h>
#include <wallet/coincontrol.h>
#include <wallet/wallet.h>

#include <QUrl>

namespace Peg {
namespace {
UniValue args(std::initializer_list<UniValue> values)
{
    UniValue array(UniValue::VARR);
    for (const auto& value : values) array.push_back(value);
    return array;
}

UniValue parent(const std::string& method, const UniValue& params)
{
    const auto reply = CallMainChainRPC(method, params, /*timeout_limit=*/5);
    if (!reply["error"].isNull()) throw std::runtime_error("Bitcoin regtest could not verify the request.");
    return reply["result"];
}

QString configuration()
{
    const auto& params = Params().GetConsensus();
    if (Params().NetworkIDString() != CBaseChainParams::PQTEST || !params.hybrid_spends || !params.has_parent_chain)
        return QObject::tr("The Bitcoin peg is only available on pqtest.");
    if (!gArgs.GetBoolArg("-validatepegin", params.has_parent_chain))
        return QObject::tr("Bitcoin peg disabled · Parent validation is off");
    if (!gArgs.GetBoolArg("-txindex", false))
        return QObject::tr("Bitcoin peg disabled · Transaction index is off");
    const auto host = gArgs.GetArg("-mainchainrpchost", DEFAULT_RPCCONNECT);
    if (host != "127.0.0.1" && host != "::1" && host != "localhost")
        return QObject::tr("Bitcoin peg requires a local regtest parent.");
    return {};
}
} // namespace

QString disabledReason(WalletModel* model)
{
    auto reason = configuration();
    if (!reason.isEmpty()) return reason;
    if (!model || !model->wallet().hybridEnabled() || model->wallet().privateKeysDisabled())
        return QObject::tr("Bitcoin peg requires a pqh wallet with private keys.");
    return {};
}

Wallet::Wallet(interfaces::Node& node, const QString& name)
    : m_node(node), m_uri("/wallet/" + QUrl::toPercentEncoding(name).toStdString())
{
}

void Wallet::check() const
{
    const auto reason = configuration();
    if (!reason.isEmpty()) throw std::runtime_error(reason.toStdString());
    if (m_node.isInitialBlockDownload() || !m_node.executeRpc("getindexinfo", args({"txindex"}), {})["txindex"]["synced"].isTrue())
        throw std::runtime_error("Waiting for the sidechain and transaction index to sync.");
    try {
        const auto info = parent("getblockchaininfo", args({}));
        if (info["chain"].get_str() == "regtest" && info["initialblockdownload"].isFalse() &&
            info["blocks"].get_int() == info["headers"].get_int() &&
            parent("getblockhash", args({0})).get_str() == Params().ParentGenesisBlockHash().GetHex()) return;
    } catch (const std::exception&) {
        throw std::runtime_error("Bitcoin peg disabled · Local parent unavailable");
    }
    throw std::runtime_error("Bitcoin peg requires a synced Bitcoin regtest parent.");
}

Contract contractFor(const CScript& script)
{
    if (!hybrid::IsProgram(script)) return {};
    const auto contract = calculate_contract(Params().GetConsensus().fedpegScript, script);
    return {QString::fromStdString(EncodeParentDestination(WitnessV0ScriptHash(contract))), script};
}

Contract Wallet::generate() const
{
    const auto pair = m_node.executeRpc("getpeginaddress", args({}), m_uri);
    const auto bytes = ParseHex(pair["claim_script"].get_str());
    const auto result = contractFor(CScript(bytes.begin(), bytes.end()));
    if (result.address.isEmpty() || result.address.toStdString() != pair["mainchain_address"].get_str()) throw std::runtime_error("Unexpected deposit contract.");
    return result;
}

static UniValue claimArgs(const Claim& claim)
{
    auto params = args({claim.transaction.toStdString(), claim.proof.toStdString(), HexStr(claim.contract.script)});
    if (!claim.destination.isEmpty()) params.push_back(claim.destination.toStdString());
    return params;
}

Claim Wallet::inspect(Claim claim) const
{
    const auto result = m_node.executeRpc("createrawpegin", claimArgs(claim), m_uri);
    CMutableTransaction tx;
    CTxDestination dest;
    if (!DecodeHexTx(tx, result["hex"].get_str(), false, true) || tx.vout.size() != 2 || !tx.vout[1].IsFee() ||
        !hybrid::IsProgram(tx.vout[0].scriptPubKey) || !ExtractDestination(tx.vout[0].scriptPubKey, dest)) {
        throw std::runtime_error("Unexpected claim output.");
    }
    claim.destination = QString::fromStdString(EncodeDestination(dest));
    claim.fee = tx.vout[1].nValue.GetAmount();
    claim.amount = tx.vout[0].nValue.GetAmount() + claim.fee;
    // createrawpegin has checked the transaction, contract and inclusion.
    // Read the same header to report depth, never infer maturity from it.
    Sidechain::Bitcoin::CTransactionRef funding;
    Sidechain::Bitcoin::CBlockHeader header;
    CDataStream(ParseHex(claim.transaction.toStdString()), SER_NETWORK, PROTOCOL_VERSION) >> funding;
    CDataStream(ParseHex(claim.proof.toStdString()), SER_NETWORK, PROTOCOL_VERSION) >> header;
    claim.required = 2 + std::max<int>(Params().GetConsensus().pegin_min_depth, funding->IsCoinBase() ? COINBASE_MATURITY : 0);
    claim.depth = parent("getblockheader", args({header.GetHash().GetHex()}))["confirmations"].get_int();
    claim.mature = result["mature"].isTrue() && claim.depth >= claim.required;
    return claim;
}

QString Wallet::submit(const Claim& claim) const
{
    if (!claim.mature || claim.destination.isEmpty()) throw std::runtime_error("Check the deposit proof first.");
    auto params = claimArgs(claim);
    params.push_back(ValueFromAmount(claim.fee));
    return QString::fromStdString(m_node.executeRpc("claimpegin", params, m_uri).get_str());
}

QString preview(interfaces::Wallet& wallet, Burn& burn)
{
    std::string decode_error;
    const auto dest = DecodeParentDestination(burn.destination.toStdString(), decode_error);
    if (!IsValidDestination(dest) || !IsHybridPegoutDestination(GetScriptForDestination(dest)))
        return QObject::tr("Use a Bitcoin regtest P2WPKH or P2TR address.");
    if (!MoneyRange(burn.amount) || burn.amount < 2 * BITCOIN_FEE)
        return QObject::tr("Burn at least 0.00002000 tRLQ to cover the Bitcoin fee and minimum payout.");
    const auto& asset = Params().GetConsensus().pegged_asset;
    const auto script = CScript() << OP_RETURN << ToByteVector(Params().ParentGenesisBlockHash()) << ToByteVector(GetScriptForDestination(dest));
    wallet::CCoinControl control;
    // Size change exactly like a real pqh output without reserving keys on every edit.
    control.destChange[asset] = WitnessUnknown{3, 32, {}, {}};
    wallet::BlindDetails blind;
    blind.ignore_blind_failure = true;
    bilingual_str error;
    int change{-1};
    const auto tx = wallet.createTransaction({{script, burn.amount, asset, CPubKey(), false}}, control, false, change, burn.fee, &blind, error);
    if (!tx) return QString::fromStdString(error.original);
    std::vector<CTxOut> spent;
    for (const auto& input : tx->vin) {
        const auto prev = wallet.getTx(input.prevout.hash);
        if (!prev || input.prevout.n >= prev->vout.size()) return QObject::tr("Missing burn input.");
        spent.push_back(prev->vout[input.prevout.n]);
    }
    if (!CheckHybridPeg(*tx, spent)) return QObject::tr("Burns require explicit pqh inputs of the test asset.");
    return {};
}

QString Wallet::submit(const Burn& burn) const
{
    const auto params = args({burn.destination.toStdString(), ValueFromAmount(burn.amount), false, false, ValueFromAmount(burn.fee)});
    return QString::fromStdString(m_node.executeRpc("sendtomainchain", params, m_uri).get_str());
}

bool readBurn(const CTransaction& tx, Burn& burn)
{
    burn = {};
    for (const auto& out : tx.vout) {
        uint256 genesis;
        CScript script;
        CTxDestination dest;
        if (out.IsFee()) burn.fee += out.nValue.GetAmount();
        if (out.scriptPubKey.IsPegoutScript(genesis, script) && genesis == Params().ParentGenesisBlockHash() &&
            out.nValue.IsExplicit() && IsHybridPegoutDestination(script) && ExtractDestination(script, dest)) {
            burn.destination = QString::fromStdString(EncodeParentDestination(dest));
            burn.amount = out.nValue.GetAmount();
        }
    }
    return !burn.destination.isEmpty();
}

// Follow the one-shot signer's single-input ancestry. A spent deposit alone
// is not evidence that the requested address received anything.
static QString payout(interfaces::Node& node, CTransactionRef tx, const Burn& burn)
{
    if (burn.amount < 2 * BITCOIN_FEE) return QObject::tr("Unpaid · Below payout minimum");
    for (int i = 0; i < 64; ++i) {
        if (tx->vin.size() != 1 || tx->IsCoinBase()) return QObject::tr("Unpaid · Mixed or mined funds");
        const auto& in = tx->vin.front();
        const auto id = in.prevout.hash.GetHex();
        if (!in.m_is_pegin) {
            CMutableTransaction prev;
            if (!DecodeHexTx(prev, node.executeRpc("getrawtransaction", args({id}), {}).get_str())) break;
            tx = MakeTransactionRef(std::move(prev));
            continue;
        }
        const int index = in.prevout.n;
        if (parent("gettxout", args({id, index, true})).isObject()) return QObject::tr("Unpaid · Deposit unspent");
        std::string decode_error;
        const auto script = HexStr(GetScriptForDestination(DecodeParentDestination(burn.destination.toStdString(), decode_error)));
        // Regtest doesn't require a parent txindex. Bound recent-block reads,
        // and leave older or unrelated reserve spends explicitly unverified.
        auto hash = parent("getbestblockhash", args({})).get_str();
        for (int n = 0; n < 20; ++n) {
            const auto block = parent("getblock", args({hash, 2}));
            if (block["confirmations"].get_int() <= 0) break;
            for (const auto& candidate : block["tx"].getValues()) {
                const auto& inputs = candidate["vin"];
                if (inputs.size() != 1 || !inputs[0]["txid"].isStr() || inputs[0]["txid"].get_str() != id ||
                    inputs[0]["vout"].get_int() != index) continue;
                for (const auto& out : candidate["vout"].getValues()) {
                    if (out["scriptPubKey"]["hex"].get_str() == script && AmountFromValue(out["value"]) == burn.amount - BITCOIN_FEE)
                        return QObject::tr("Matching Bitcoin payment confirmed");
                }
            }
            if (!block["previousblockhash"].isStr()) break;
            hash = block["previousblockhash"].get_str();
        }
        return QObject::tr("Payout unverified in last 20 blocks");
    }
    return QObject::tr("Payout unknown");
}

Status Wallet::status(const CTransactionRef& tx) const
{
    Burn burn;
    if (!readBurn(*tx, burn)) throw std::runtime_error("Expected a Bitcoin withdrawal.");
    const auto location = m_node.executeRpc("gettransaction", args({tx->GetHash().GetHex()}), m_uri);
    Status result;
    if (location["confirmations"].get_int() > 0) {
        const auto block = uint256S(location["blockhash"].get_str());
        const auto evidence = m_node.getTransactionEvidence(tx, block, location["blockheight"].get_int());
        result.certified = evidence.block.certificate.has_value();
    }
    try {
        result.payout = payout(m_node, tx, burn);
    } catch (const UniValue&) {
        result.payout = QObject::tr("Payout unknown · Missing ancestry");
    } catch (const std::exception&) {
        result.payout = QObject::tr("Payout unknown · Check parent");
    }
    return result;
}
} // namespace Peg
