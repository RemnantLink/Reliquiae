// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_QT_PEGWALLET_H
#define BITCOIN_QT_PEGWALLET_H

#include <primitives/transaction.h>
#include <QString>

namespace interfaces {
class Node;
class Wallet;
}
class WalletModel;

// C3 only. Parent RPC and certificate reads run on the client worker.
namespace Peg {
constexpr CAmount BITCOIN_FEE{1000}; // test_framework.pq_peg
QString disabledReason(WalletModel* model);

struct Contract {
    QString address;
    CScript script;
};
struct Claim {
    Contract contract;
    QString transaction, proof, destination;
    CAmount amount{0}, fee{0};
    int depth{0}, required{0};
    bool mature{false};
};
struct Burn {
    QString destination;
    CAmount amount{0}, fee{0};
};
struct Status {
    bool certified{false};
    QString payout;
};

Contract contractFor(const CScript& script);
QString preview(interfaces::Wallet& wallet, Burn& burn);
bool readBurn(const CTransaction& tx, Burn& burn);

class Wallet
{
public:
    Wallet(interfaces::Node& node, const QString& name);
    void check() const;
    Contract generate() const;
    Claim inspect(Claim claim) const;
    QString submit(const Claim& claim) const;
    QString submit(const Burn& burn) const;
    Status status(const CTransactionRef& tx) const;

private:
    interfaces::Node& m_node;
    std::string m_uri;
};
} // namespace Peg
#endif // BITCOIN_QT_PEGWALLET_H
