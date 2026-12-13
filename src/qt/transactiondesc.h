// Copyright (c) 2011-2018 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_QT_TRANSACTIONDESC_H
#define BITCOIN_QT_TRANSACTIONDESC_H

#include <QObject>
#include <QString>
#include <QStringList>
#include <optional>

class TransactionRecord;

namespace interfaces {
class Node;
class Wallet;
struct WalletTx;
struct TransactionEvidence;
struct WalletTxStatus;
}

/** Provide a human-readable extended HTML description of a transaction.
 */
class TransactionDesc: public QObject
{
    Q_OBJECT

public:
    enum class Input { Unknown, Pruned, Coinbase, Peg, Other, Hybrid, Mixed };
    struct Facts {
        Input type{Input::Unknown};
        std::optional<quint64> witness;
        quint64 stack{0};
        QStringList inputs;
        int height{-1};
        int bitmap{0};
        QString fee;
    };
    static Facts inspect(const interfaces::TransactionEvidence& evidence, int unit);
    static QString inputName(Input type);
    static QString toHTML(interfaces::Node& node, interfaces::Wallet& wallet, TransactionRecord *rec, int unit);

private:
    TransactionDesc() {}

    static QString FormatTxStatus(const interfaces::WalletTx& wtx, const interfaces::WalletTxStatus& status, bool inMempool, int numBlocks);
};

Q_DECLARE_METATYPE(TransactionDesc::Facts)
Q_DECLARE_METATYPE(TransactionDesc::Input)
#endif // BITCOIN_QT_TRANSACTIONDESC_H
