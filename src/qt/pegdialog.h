// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_QT_PEGDIALOG_H
#define BITCOIN_QT_PEGDIALOG_H

#include <qt/pegwallet.h>
#include <qt/walletmodel.h>

#include <QDialog>

class QGridLayout;
class QLabel;
class QLineEdit;
class QMenu;
class QVBoxLayout;
class WalletFrame;

void addPegActions(QMenu* menu, WalletFrame* frame);

class PegDialog : public QDialog
{
public:
    void reject() override;

protected:
    PegDialog(WalletModel& model, QWidget* parent, bool deposit);
    QLabel* row(const QString& caption);
    void message(const QString& text);
    bool unlock();
    void busy(bool pending);
    void receipt(const QString& caption, const QString& id);

    WalletModel& m_model;
    QVBoxLayout* m_form;
    QPushButton *m_action, *m_more;
    QLabel* m_message;
    std::optional<WalletModel::UnlockContext> m_unlock;

private:
    QGridLayout* m_values;
    QPushButton* m_cancel;
    bool m_busy{false};
};

class DepositDialog : public PegDialog
{
public:
    DepositDialog(WalletModel& model, QWidget* parent, const CScript& saved = {});
    void showClaim(const Peg::Claim& claim);

private:
    void generate();
    void load(const Peg::Contract& pair);
    void inspect();
    void submit();
    Peg::Claim m_claim;
    QLabel *m_address, *m_destination, *m_depth, *m_amount, *m_fee, *m_net;
    QLineEdit *m_transaction, *m_proof;
    QWidget *m_fields, *m_output;
};

class WithdrawDialog : public PegDialog
{
public:
    WithdrawDialog(WalletModel& model, QWidget* parent);
    void showStatus(const Peg::Status& status);

private:
    void preview();
    void confirm();
    void track(const CTransactionRef& tx);
    void refresh();
    Peg::Burn m_burn;
    CTransactionRef m_tx;
    QLineEdit *m_address, *m_amount;
    QLabel *m_fee, *m_net, *m_certification{nullptr}, *m_payout{nullptr};
};

#endif // BITCOIN_QT_PEGDIALOG_H
