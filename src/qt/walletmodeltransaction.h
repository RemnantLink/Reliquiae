// Copyright (c) 2011-2021 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_QT_WALLETMODELTRANSACTION_H
#define BITCOIN_QT_WALLETMODELTRANSACTION_H

#include <primitives/transaction.h>
#include <qt/sendcoinsrecipient.h>

#include <consensus/amount.h>

#include <QObject>

class SendAssetsRecipient;

namespace interfaces {
class Node;
class Wallet;
}

/** Data model for a walletmodel transaction. */
class WalletModelTransaction
{
public:
    explicit WalletModelTransaction(const QList<SendAssetsRecipient> &recipients);

    QList<SendAssetsRecipient> getRecipients() const;

    CTransactionRef& getWtx();
    void setWtx(const CTransactionRef&);

    unsigned int getTransactionSize() const;

    struct Payment {
        enum class Inputs { Unknown, Hybrid, Other, Mixed, Peg };
        Inputs inputs{Inputs::Unknown};
        size_t count{0};
        size_t witness_bytes{0};
        unsigned int vsize{0};
        bool signed_hybrid{false};
        bool change{false};
        CAmount fee{0};
        CAmountMap total;
    };
    Payment payment(interfaces::Wallet& wallet) const;
    void setChangePosition(int pos) { has_change = pos >= 0; }

    void setTransactionFee(const CAmount& newFee);
    CAmount getTransactionFee() const;

    CAmountMap getTotalTransactionAmount() const;

    void reassignAmounts(const std::vector<CAmount>& out_amounts, int nChangePosRet); // needed for the subtract-fee-from-amount feature

private:
    QList<SendAssetsRecipient> recipients;
    CTransactionRef wtx;
    bool has_change{false};
    CAmount fee;
};

#endif // BITCOIN_QT_WALLETMODELTRANSACTION_H
