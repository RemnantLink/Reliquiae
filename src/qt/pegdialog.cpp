// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <qt/pegdialog.h>

#include <qt/bitcoinunits.h>
#include <qt/clientmodel.h>
#include <qt/guiutil.h>
#include <qt/reliquiaestyle.h>
#include <qt/walletframe.h>

#include <chainparams.h>
#include <interfaces/node.h>
#include <key_io.h>
#include <univalue.h>

#include <algorithm>

#include <QGridLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QPushButton>
#include <QRegularExpressionValidator>
#include <QSettings>
#include <QTimer>
#include <QVBoxLayout>

namespace {
QString side(CAmount amount)
{
    return BitcoinUnits::formatWithUnit(BitcoinUnits::BTC, amount);
}

QString bitcoin(CAmount amount)
{
    return BitcoinUnits::format(BitcoinUnits::BTC, amount) + QObject::tr(" regtest BTC");
}

// No QWidget or wallet model access on the worker. Bind every RPC to
// this wallet, including when another wallet is selected during a read.
template <typename Read, typename Apply>
void request(WalletModel& model, QObject* recipient, Read read, Apply apply, bool check = true)
{
    model.clientModel().requestSnapshot(recipient, [name = model.getWalletName(), read, apply, check](interfaces::Node& node) {
        Peg::Wallet wallet(node, name);
        decltype(read(wallet)) result{};
        QString error;
        try {
            if (check) wallet.check();
            result = read(wallet);
        } catch (const UniValue& e) {
            error = e["message"].isStr() ? QString::fromStdString(e["message"].get_str()) : QObject::tr("Wallet unavailable.");
        } catch (const std::exception& e) {
            error = QString::fromUtf8(e.what());
        }
        return [apply, result, error] { apply(result, error); };
    });
}

QLineEdit* field(const QString& name, const char* id)
{
    auto* edit = new QLineEdit;
    edit->setObjectName(id);
    edit->setAccessibleName(name);
    edit->setPlaceholderText(name);
    return edit;
}

void openDialog(QDialog* dialog)
{
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->show();
}
} // namespace

void addPegActions(QMenu* menu, WalletFrame* frame)
{
    auto* reason = menu->addAction(QObject::tr("Checking Bitcoin regtest…"));
    reason->setEnabled(false);
    auto* deposit = menu->addAction(QObject::tr("Deposit from Bitcoin (regtest)…"));
    auto* withdraw = menu->addAction(QObject::tr("Withdraw to Bitcoin…"));
    menu->addSeparator();
    auto update = [=](const QString& text) {
        reason->setText(text);
        reason->setVisible(!text.isEmpty());
        deposit->setVisible(text.isEmpty());
        withdraw->setVisible(text.isEmpty());
    };
    update(QObject::tr("Checking Bitcoin regtest…"));
    QObject::connect(menu, &QMenu::aboutToShow, frame, [=] {
        auto* model = frame->currentWalletModel();
        const auto disabled = Peg::disabledReason(model);
        if (!disabled.isEmpty()) return update(disabled);
        update(QObject::tr("Checking Bitcoin regtest…"));
        request(*model, frame, [](const Peg::Wallet&) { return true; }, [=](bool, const QString& error) {
            if (frame->currentWalletModel() == model) update(error);
        });
    });
    QObject::connect(deposit, &QAction::triggered, frame, [=] {
        auto* model = frame->currentWalletModel();
        if (Peg::disabledReason(model).isEmpty()) openDialog(new DepositDialog(*model, frame));
    });
    QObject::connect(withdraw, &QAction::triggered, frame, [=] {
        auto* model = frame->currentWalletModel();
        if (Peg::disabledReason(model).isEmpty()) openDialog(new WithdrawDialog(*model, frame));
    });
}

PegDialog::PegDialog(WalletModel& model, QWidget* parent, bool deposit) : QDialog(parent), m_model(model)
{
    using namespace Reliquiae;
    setObjectName(deposit ? "deposit" : "withdraw");
    auto* body = dialogSheet(this, deposit ? tr("Deposit from Bitcoin (regtest)") : tr("Withdraw to Bitcoin"),
                             deposit ? Symbol::Receive : Symbol::Send, deposit ? 632 : 545);
    setMinimumSize(690, deposit ? 632 : 545);
    body->setSizeConstraint(QLayout::SetMinimumSize);
    m_form = new QVBoxLayout;
    m_form->setContentsMargins(0, 7, 0, 0);
    m_form->setSpacing(20);
    body->addLayout(m_form);
    m_values = new QGridLayout;
    m_values->setVerticalSpacing(14);
    body->addLayout(m_values);
    m_message = label({});
    m_message->setObjectName("errorMessage");
    m_message->setWordWrap(true);
    m_message->hide();
    body->addWidget(m_message);
    auto* explanation = label(deposit ?
        tr("Hybrid protection starts at the claim. The wallet signs with Schnorr and ML-DSA-65.") :
        tr("Both signatures authorize a burn on Reliquiae. A separate test signer checks the certified burn. <b>A burn does not guarantee a payout.</b>"));
    explanation->setTextFormat(Qt::RichText);
    explanation->setWordWrap(true);
    body->addWidget(explanation);
    auto* custody = notice(tr("<b>Bitcoin-side custody is a classical 3-of-4 multisig.</b> Bitcoin checks ECDSA only. The test keys are public."), true);
    custody->findChild<QLabel*>("noticeText")->setTextFormat(Qt::RichText);
    body->addWidget(custody);
    body->addWidget(divider());
    auto* buttons = new QHBoxLayout;
    body->addLayout(buttons);
    m_more = new QPushButton;
    m_more->setProperty("link", true);
    m_more->setAutoDefault(false);
    m_more->hide();
    buttons->addWidget(m_more);
    buttons->addStretch();
    m_cancel = new QPushButton(tr("Cancel"));
    m_cancel->setDefault(true);
    connect(m_cancel, &QPushButton::clicked, this, &QDialog::reject);
    buttons->addWidget(m_cancel);
    m_action = new QPushButton;
    m_action->setObjectName("pegAction");
    m_action->setProperty("primary", true);
    m_action->setAutoDefault(false);
    m_action->setEnabled(false);
    buttons->addWidget(m_action);
}

void PegDialog::reject()
{
    if (!m_busy || !m_unlock) QDialog::reject();
}

void PegDialog::message(const QString& text)
{
    m_message->setText(text);
    m_message->setVisible(!text.isEmpty());
    if (isVisible()) adjustSize();
}

bool PegDialog::unlock()
{
    m_unlock.emplace(m_model.requestUnlock());
    if (m_unlock->isValid()) return true;
    m_unlock.reset();
    return false;
}

void PegDialog::busy(bool pending)
{
    m_busy = pending;
    if (!pending) m_unlock.reset();
    m_action->setEnabled(!pending);
    m_more->setEnabled(!pending);
    m_cancel->setEnabled(!pending || !m_unlock);
    message(pending ? tr("Checking Bitcoin regtest…") : QString{});
}

QLabel* PegDialog::row(const QString& caption)
{
    const auto index = m_values->rowCount();
    auto* value = Reliquiae::label("—", "strong");
    value->setAccessibleName(caption);
    m_values->addWidget(Reliquiae::label(caption, "muted"), index, 0);
    m_values->addWidget(value, index, 1, Qt::AlignRight);
    return value;
}

void PegDialog::receipt(const QString& caption, const QString& id)
{
    m_more->hide();
    m_action->hide();
    m_cancel->setText(tr("Close"));
    m_form->addWidget(Reliquiae::addressBox(new QLabel(id), caption));
    adjustSize();
}

DepositDialog::DepositDialog(WalletModel& model, QWidget* parent, const CScript& saved) : PegDialog(model, parent, true)
{
    m_address = new QLabel;
    m_address->setObjectName("contractAddress");
    m_form->addWidget(Reliquiae::addressBox(m_address, tr("Regtest deposit address")));
    m_destination = new QLabel;
    m_output = Reliquiae::addressBox(m_destination, tr("Claim to a new pqh address"));
    m_form->addWidget(m_output);
    m_output->hide();
    m_fields = new QWidget;
    auto* inputs = new QVBoxLayout(m_fields);
    inputs->setContentsMargins(0, 0, 0, 0);
    m_transaction = field(tr("Bitcoin transaction hex"), "parentTransaction");
    m_proof = field(tr("Bitcoin inclusion proof (gettxoutproof)"), "parentProof");
    for (auto* edit : {m_transaction, m_proof}) {
        edit->setMaxLength(8000000);
        inputs->addWidget(edit);
    }
    m_form->addWidget(m_fields);
    setTabOrder(m_transaction, m_proof);
    setTabOrder(m_proof, m_more);
    m_transaction->setFocus();
    m_depth = row(tr("Parent confirmations"));
    m_depth->setObjectName("parentDepth");
    const auto depths = tr("%1 + 2 wallet blocks · Coinbase 100 + 2").arg(Params().GetConsensus().pegin_min_depth);
    m_depth->setText(depths);
    m_amount = row(tr("Test deposit"));
    m_fee = row(tr("Claim fee"));
    m_net = row(tr("Receive"));
    m_more->setText(tr("Edit proof"));
    connect(m_more, &QPushButton::clicked, this, [this, depths] {
        m_claim.mature = false;
        m_fields->show();
        m_output->hide();
        m_more->hide();
        m_action->setText(tr("Check proof"));
        m_depth->setText(depths);
        m_depth->setStyleSheet({});
        for (auto* value : {m_amount, m_fee, m_net}) value->setText("—");
        message({});
    });
    connect(m_action, &QPushButton::clicked, this, [this] {
        if (m_claim.contract.address.isEmpty()) generate();
        else if (m_claim.mature) submit();
        else inspect();
    });
    m_action->setText(tr("Generate address"));
    if (!saved.empty()) {
        load(Peg::contractFor(saved));
        return;
    }
    // Keep an outstanding contract across dialog closes and restarts. The
    // fixed C3 script lets us reconstruct the pair without trusting a label.
    for (const auto& entry : model.wallet().getAddresses()) {
        if (entry.purpose == "pegin" && model.wallet().isSpendable(entry.dest)) {
            load(Peg::contractFor(GetScriptForDestination(entry.dest)));
            return;
        }
    }
    generate();
}

void DepositDialog::generate()
{
    if (m_model.wallet().isLocked() && !unlock()) {
        m_action->setEnabled(true);
        return;
    }
    busy(true);
    request(m_model, this, [](const Peg::Wallet& wallet) { return wallet.generate(); },
        [this](const Peg::Contract& pair, const QString& error) {
            busy(false);
            if (!error.isEmpty()) return message(error);
            load(pair);
        });
}

void DepositDialog::load(const Peg::Contract& pair)
{
    CTxDestination dest;
    std::string purpose;
    if (pair.address.isEmpty() || !ExtractDestination(pair.script, dest) || !m_model.wallet().isSpendable(dest) ||
        !m_model.wallet().getAddress(dest, nullptr, nullptr, &purpose) ||
        (purpose != "pegin" && !m_model.wallet().setAddressBook(dest, "", "pegin"))) {
        message(tr("Could not save this wallet’s pqh claim script."));
        return;
    }
    m_claim.contract = pair;
    m_address->setText(pair.address);
    m_address->setAccessibleDescription(pair.address);
    m_action->setText(tr("Check proof"));
    m_action->setEnabled(true);
}

void DepositDialog::inspect()
{
    m_claim.transaction = m_transaction->text().trimmed();
    m_claim.proof = m_proof->text().trimmed();
    if (m_claim.transaction.isEmpty() || m_claim.proof.isEmpty()) return message(tr("Paste both the transaction and its proof."));
    if (m_claim.destination.isEmpty() && m_model.wallet().isLocked() && !unlock()) return;
    busy(true);
    m_fields->setEnabled(false);
    request(m_model, this, [claim = m_claim](const Peg::Wallet& wallet) { return wallet.inspect(claim); },
        [this](const Peg::Claim& claim, const QString& error) {
            busy(false);
            m_fields->setEnabled(true);
            if (!error.isEmpty()) return message(error);
            showClaim(claim);
        });
}

void DepositDialog::showClaim(const Peg::Claim& claim)
{
    m_claim = claim;
    m_fields->hide();
    m_output->show();
    m_destination->setText(claim.destination);
    m_destination->setAccessibleDescription(claim.destination);
    m_depth->setText(claim.depth < 0 ? tr("Proof is outside the active chain") :
        (claim.mature ? tr("✓  %1 of %2 · ready") : tr("%1 of %2 · immature proof")).arg(claim.depth).arg(claim.required));
    m_depth->setStyleSheet("color:" + (claim.mature ? Reliquiae::success() : Reliquiae::attention()).name());
    m_amount->setText(bitcoin(claim.amount));
    m_fee->setText(side(claim.fee));
    m_net->setText(side(claim.amount - claim.fee));
    m_action->setText(claim.mature ? tr("Sign and claim") : tr("Check again"));
    m_more->show();
    adjustSize();
}

void DepositDialog::submit()
{
    if (!unlock()) return;
    busy(true);
    request(m_model, this, [claim = m_claim](const Peg::Wallet& wallet) { return wallet.submit(claim); },
        [this](const QString& id, const QString& error) {
            busy(false);
            if (!error.isEmpty()) {
                m_claim.mature = false;
                m_action->setText(tr("Check again"));
                m_depth->setStyleSheet({});
                m_depth->setText(tr("Recheck proof"));
                return message(error);
            }
            CTxDestination dest;
            if (ExtractDestination(m_claim.contract.script, dest)) m_model.wallet().setAddressBook(dest, "", "receive");
            m_fields->hide();
            m_output->hide();
            receipt(tr("Claim transaction ID"), id);
        });
}

WithdrawDialog::WithdrawDialog(WalletModel& model, QWidget* parent) : PegDialog(model, parent, false)
{
    auto* fields = new QGridLayout;
    fields->setColumnMinimumWidth(0, 150);
    fields->setColumnStretch(1, 1);
    fields->setVerticalSpacing(20);
    fields->setHorizontalSpacing(12);
    m_form->addLayout(fields);
    m_address = field(tr("Regtest destination"), "burnAddress");
    auto font = GUIUtil::fixedPitchFont(QSettings().value("UseEmbeddedMonospacedFont", true).toBool());
    font.setPixelSize(14);
    m_address->setFont(font);
    // Keep long P2TR addresses fully visible, including on read-only receipts.
    connect(m_address, &QLineEdit::textChanged, this, [this](const QString& text) {
        // The regtest HRP is four characters. A v1 32-byte program has
        // 64 characters including the checksum.
        const int width = m_address->fontMetrics().horizontalAdvance(text.left(64)) + 36;
        setMinimumWidth(std::max(690, 54 + 162 + width));
        adjustSize();
    });
    m_amount = field(tr("Amount to burn"), "burnAmount");
    m_address->setFocus();
    m_amount->setValidator(new QRegularExpressionValidator(QRegularExpression("[0-9]{0,8}(\\.[0-9]{0,8})?"), this));
    fields->addWidget(Reliquiae::label(m_address->accessibleName(), "strong"), 0, 0);
    fields->addWidget(m_address, 0, 1, 1, 2);
    fields->addWidget(Reliquiae::label(m_amount->accessibleName(), "strong"), 1, 0);
    fields->addWidget(m_amount, 1, 1);
    setTabOrder(m_address, m_amount);
    setTabOrder(m_amount, m_more);
    fields->addWidget(Reliquiae::label(BitcoinUnits::shortName(BitcoinUnits::BTC), "strong"), 1, 2);
    m_fee = row(tr("Sidechain fee"));
    m_fee->setObjectName("sidechainFee");
    row(tr("Bitcoin fee"))->setText(bitcoin(Peg::BITCOIN_FEE));
    m_net = row(tr("If paid"));
    m_net->setObjectName("ifPaid");
    m_action->setText(tr("Review burn"));
    connect(m_action, &QPushButton::clicked, this, &WithdrawDialog::confirm);
    auto* debounce = new QTimer(this);
    debounce->setSingleShot(true);
    connect(debounce, &QTimer::timeout, this, &WithdrawDialog::preview);
    for (auto* edit : {m_address, m_amount}) {
        connect(edit, &QLineEdit::textChanged, this, [this, debounce] {
            m_action->setEnabled(false);
            m_fee->setText("—");
            m_net->setText("—");
            debounce->start(250);
        });
    }

    auto* history = new QMenu(m_more);
    history->setObjectName("burnHistory");
    for (const auto& entry : model.wallet().getWalletTxs()) {
        Peg::Burn burn;
        if (!entry.tx || !Peg::readBurn(*entry.tx, burn)) continue;
        const auto id = QString::fromStdString(entry.tx->GetHash().GetHex());
        auto* action = history->addAction(side(burn.amount) + " · " + Reliquiae::abbreviated(id), this, [this, tx = entry.tx] { track(tx); });
        action->setData(id);
    }
    if (!history->isEmpty()) {
        m_more->setText(tr("Past burns"));
        m_more->setMenu(history);
        m_more->show();
    }
}

void WithdrawDialog::preview()
{
    if (m_tx) return;
    m_burn = {};
    m_burn.destination = m_address->text().trimmed();
    if (m_burn.destination.isEmpty() || m_amount->text().isEmpty()) return message({});
    if (!BitcoinUnits::parse(BitcoinUnits::BTC, m_amount->text(), &m_burn.amount)) return message(tr("Invalid burn amount."));
    const auto error = Peg::preview(m_model.wallet(), m_burn);
    message(error);
    if (!error.isEmpty()) return;
    m_fee->setText(side(m_burn.fee));
    m_net->setText(bitcoin(m_burn.amount - Peg::BITCOIN_FEE));
    m_action->setEnabled(true);
}

void WithdrawDialog::confirm()
{
    QMessageBox review(QMessageBox::Warning, Reliquiae::title(tr("Confirm irreversible burn")),
        tr("Burn %1 plus %2 sidechain fee?\n\nRegtest destination\n%3\n\nBitcoin fee  %4\nIf paid  %5\n\n"
           "Schnorr and ML-DSA-65 authorize this irreversible burn. The separate test signer rejects mixed or mined funds "
           "and permits one payout per deposit. A burn does not guarantee a payout.")
            .arg(side(m_burn.amount), side(m_burn.fee), m_burn.destination, bitcoin(Peg::BITCOIN_FEE), bitcoin(m_burn.amount - Peg::BITCOIN_FEE)),
        QMessageBox::Cancel, this);
    auto* burn = review.addButton(tr("Sign and burn"), QMessageBox::DestructiveRole);
    review.setTextFormat(Qt::PlainText);
    review.setDefaultButton(QMessageBox::Cancel);
    review.exec();
    if (review.clickedButton() != burn || !unlock()) return;
    busy(true);
    m_address->setReadOnly(true);
    m_amount->setReadOnly(true);
    request(m_model, this, [terms = m_burn](const Peg::Wallet& wallet) { return wallet.submit(terms); },
        [this](const QString& id, const QString& error) {
            busy(false);
            if (!error.isEmpty()) {
                m_address->setReadOnly(false);
                m_amount->setReadOnly(false);
                m_action->setEnabled(false);
                preview();
                return message(error);
            }
            const auto tx = m_model.wallet().getTx(uint256S(id.toStdString()));
            if (tx) track(tx);
            else receipt(tr("Burn transaction ID · Status unavailable"), id);
        });
}

void WithdrawDialog::track(const CTransactionRef& tx)
{
    if (!Peg::readBurn(*tx, m_burn)) return;
    m_tx = tx;
    m_address->setReadOnly(true);
    m_amount->setReadOnly(true);
    m_address->setText(m_burn.destination);
    m_amount->setText(BitcoinUnits::format(BitcoinUnits::BTC, m_burn.amount, false, BitcoinUnits::SeparatorStyle::NEVER));
    m_fee->setText(side(m_burn.fee));
    m_net->setText(m_burn.amount >= 2 * Peg::BITCOIN_FEE ? bitcoin(m_burn.amount - Peg::BITCOIN_FEE) : tr("Below payout minimum"));
    receipt(tr("Burn transaction ID"), QString::fromStdString(tx->GetHash().GetHex()));
    setMinimumHeight(680);
    showStatus({false, tr("Checking…")});
    message({});
    refresh();
}

void WithdrawDialog::refresh()
{
    const auto tip = m_model.node().getBestBlockHash();
    request(m_model, this, [tx = m_tx](const Peg::Wallet& wallet) { return wallet.status(tx); },
        [this, tip](const Peg::Status& status, const QString& error) {
            if (tip != m_model.node().getBestBlockHash()) return refresh();
            if (error.isEmpty()) showStatus(status);
            else {
                m_certification->setText(tr("Unknown"));
                m_payout->setText(tr("Unknown"));
            }
            QTimer::singleShot(5000, this, &WithdrawDialog::refresh);
        }, false);
}

void WithdrawDialog::showStatus(const Peg::Status& status)
{
    if (!m_certification) {
        m_certification = row(tr("Burn certification"));
        m_payout = row(tr("Bitcoin payout"));
        m_payout->setObjectName("payout");
        m_certification->setObjectName("certification");
    }
    m_certification->setText(status.certified ? tr("Certified") : tr("Not yet certified"));
    m_payout->setText(status.payout);
    adjustSize();
}
