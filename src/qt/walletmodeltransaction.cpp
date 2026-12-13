// Copyright (c) 2011-2020 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifdef HAVE_CONFIG_H
#include <config/bitcoin-config.h>
#endif

#include <qt/walletmodeltransaction.h>

#include <policy/policy.h>
#include <interfaces/wallet.h>
#include <pq_key.h>

#define SendCoinsRecipient SendAssetsRecipient

WalletModelTransaction::WalletModelTransaction(const QList<SendCoinsRecipient> &_recipients) :
    recipients(_recipients),
    fee(0)
{
}

QList<SendCoinsRecipient> WalletModelTransaction::getRecipients() const
{
    return recipients;
}

CTransactionRef& WalletModelTransaction::getWtx()
{
    return wtx;
}

void WalletModelTransaction::setWtx(const CTransactionRef& newTx)
{
    wtx = newTx;
}

WalletModelTransaction::Payment WalletModelTransaction::payment(interfaces::Wallet& wallet) const
{
    Payment result;
    result.fee = fee;
    result.total = getTotalTransactionAmount();
    result.total[::policyAsset] += fee;
    result.change = has_change;
    if (!wtx || wtx->vin.empty()) return result;
    result.vsize = getTransactionSize();
    result.count = wtx->vin.size();

    // Only classify inputs whose spent scripts are known. A v3 recipient
    // says nothing about the witness used to fund the payment.
    size_t hybrid_inputs{0};
    for (const auto& input : wtx->vin) {
        if (input.m_is_pegin) {
            result.inputs = Payment::Inputs::Peg;
            return result;
        }
        const auto prev = wallet.getTx(input.prevout.hash);
        if (!prev || input.prevout.n >= prev->vout.size()) return result;
        if (hybrid::IsProgram(prev->vout[input.prevout.n].scriptPubKey)) ++hybrid_inputs;
    }
    if (hybrid_inputs != result.count) {
        result.inputs = hybrid_inputs ? Payment::Inputs::Mixed : Payment::Inputs::Other;
        return result;
    }

    // For an unsigned estimate use the wallet's exact witness serialization
    // on a scratch copy. Never add dummy signatures to a payment or PSBT.
    const auto shape = pq::SpendWitness();
    CMutableTransaction sized(*wtx);
    sized.witness.vtxinwit.resize(result.count);
    bool signed_inputs{true};
    size_t bytes{0};
    for (auto& witness : sized.witness.vtxinwit) {
        if (witness.scriptWitness.IsNull()) {
            signed_inputs = false;
            witness.scriptWitness = shape;
        }
        const auto& stack = witness.scriptWitness.stack;
        if (stack.size() != shape.stack.size()) return result;
        for (size_t i = 0; i < stack.size(); ++i) {
            if (stack[i].size() != shape.stack[i].size()) return result;
        }
        bytes += GetSerializeSize(witness);
    }
    result.inputs = Payment::Inputs::Hybrid;
    result.witness_bytes = bytes;
    result.signed_hybrid = signed_inputs;
    if (!signed_inputs) result.vsize = GetVirtualTransactionSize(CTransaction(sized));
    return result;
}

unsigned int WalletModelTransaction::getTransactionSize() const
{
    return wtx ? GetVirtualTransactionSize(*wtx) : 0;
}

CAmount WalletModelTransaction::getTransactionFee() const
{
    return fee;
}

void WalletModelTransaction::setTransactionFee(const CAmount& newFee)
{
    fee = newFee;
}

void WalletModelTransaction::reassignAmounts(const std::vector<CAmount>& outAmounts, int nChangePosRet)
{
    const CTransaction* walletTransaction = wtx.get();
    int i = 0;
    for (auto it = recipients.begin(); it != recipients.end(); ++it)
    {
        auto& rcp = (*it);

        {
            if (i == nChangePosRet)
                i++;
            rcp.asset_amount = g_con_elementsmode ? outAmounts[i] : walletTransaction->vout[i].nValue.GetAmount();
            i++;
        }
    }
}

CAmountMap WalletModelTransaction::getTotalTransactionAmount() const
{
    CAmountMap totalTransactionAmount;
    for (const auto &rcp : recipients)
    {
        totalTransactionAmount[rcp.asset] += rcp.asset_amount;
    }
    return totalTransactionAmount;
}
