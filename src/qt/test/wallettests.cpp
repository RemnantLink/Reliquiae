// Copyright (c) 2015-2021 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <qt/test/wallettests.h>
#include <qt/test/util.h>

#include <interfaces/chain.h>
#include <interfaces/node.h>
#include <qt/askpassphrasedialog.h>
#include <qt/bitcoinamountfield.h>
#include <qt/networkstyle.h>
#include <QAccessible>
#include <QTabBar>
#include <QStyleHints>
#include <qt/clientmodel.h>
#include <qt/coincontroldialog.h>
#include <qt/optionsmodel.h>
#include <qt/platformstyle.h>
#include <qt/pegdialog.h>
#include <qt/walletframe.h>
#include <QMenu>
#include <qt/qvalidatedlineedit.h>
#include <qt/qrimagewidget.h>
#include <qt/reliquiaestyle.h>
#include <wallet/coincontrol.h>
#include <consensus/validation.h>
#include <consensus/hybrid_block.h>
#include <node/miner.h>
#include <pq_key.h>
#include <QComboBox>
#include <QClipboard>
#include <QSettings>
#include <QScopeGuard>
#include <QUuid>
#include <QMessageBox>
#include <qt/sendcoinsdialog.h>
#include <qt/sendcoinsentry.h>
#include <qt/transactiontablemodel.h>
#include <qt/transactiondesc.h>
#include <qt/transactiondescdialog.h>
#include <qt/rpcconsole.h>
#include <QTabWidget>
#include <QToolButton>
#include <QTableView>
#include <qt/transactionview.h>
#include <qt/walletmodel.h>
#include <key_io.h>
#include <policy/policy.h>
#include <test/util/setup_common.h>
#include <validation.h>
#include <wallet/wallet.h>
#include <qt/overviewpage.h>
#include <qt/receivecoinsdialog.h>
#include <qt/recentrequeststablemodel.h>
#include <qt/receiverequestdialog.h>

#include <chrono>
#include <memory>

#include <QAbstractButton>
#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QPushButton>
#include <QTimer>
#include <QVBoxLayout>
#include <QTextEdit>
#include <QListView>
#include <QDialogButtonBox>

using wallet::AddWallet;
using wallet::CWallet;
using wallet::CreateMockWalletDatabase;
using wallet::RemoveWallet;
using wallet::WALLET_FLAG_DESCRIPTORS;
using wallet::WalletContext;
using wallet::WalletDescriptor;
using wallet::WalletRescanReserver;

namespace
{
//! Press "Yes" or "Cancel" buttons in modal send confirmation dialog.
void ConfirmSend(QString* text = nullptr, bool cancel = false)
{
    QTimer::singleShot(0, [text, cancel]() {
        for (QWidget* widget : QApplication::topLevelWidgets()) {
            if (widget->inherits("SendConfirmationDialog")) {
                SendConfirmationDialog* dialog = qobject_cast<SendConfirmationDialog*>(widget);
                if (text) *text = dialog->text();
                QAbstractButton* button = dialog->button(cancel ? QMessageBox::Cancel : QMessageBox::Yes);
                button->setEnabled(true);
                button->click();
            }
        }
    });
}

//! Send coins to address and return txid.
uint256 SendCoins(CWallet& wallet, SendCoinsDialog& sendCoinsDialog, const CTxDestination& address, CAmount amount, bool rbf)
{
    QVBoxLayout* entries = sendCoinsDialog.findChild<QVBoxLayout*>("entries");
    SendCoinsEntry* entry = qobject_cast<SendCoinsEntry*>(entries->itemAt(0)->widget());
    entry->findChild<QValidatedLineEdit*>("payTo")->setText(QString::fromStdString(EncodeDestination(address)));
    entry->findChild<BitcoinAmountField*>("payAmount")->setValue(amount);
    sendCoinsDialog.findChild<QFrame*>("frameFee")
        ->findChild<QFrame*>("frameFeeSelection")
        ->findChild<QCheckBox*>("optInRBF")
        ->setCheckState(rbf ? Qt::Checked : Qt::Unchecked);
    uint256 txid;
    boost::signals2::scoped_connection c(wallet.NotifyTransactionChanged.connect([&txid](const uint256& hash, ChangeType status) {
        if (status == CT_NEW) txid = hash;
    }));
    ConfirmSend();
    bool invoked = QMetaObject::invokeMethod(&sendCoinsDialog, "sendButtonClicked", Q_ARG(bool, false));
    assert(invoked);
    return txid;
}

//! Find index of txid in transaction list.
QModelIndex FindTx(const QAbstractItemModel& model, const uint256& txid)
{
    QString hash = QString::fromStdString(txid.ToString());
    int rows = model.rowCount({});
    for (int row = 0; row < rows; ++row) {
        QModelIndex index = model.index(row, 0, {});
        if (model.data(index, TransactionTableModel::TxHashRole) == hash) {
            return index;
        }
    }
    return {};
}

//! Invoke bumpfee on txid and check results.
void BumpFee(TransactionView& view, const uint256& txid, bool expectDisabled, std::string expectError, bool cancel)
{
    QTableView* table = view.findChild<QTableView*>("transactionView");
    QModelIndex index = FindTx(*table->selectionModel()->model(), txid);
    QVERIFY2(index.isValid(), "Could not find BumpFee txid");

    // Select row in table, invoke context menu, and make sure bumpfee action is
    // enabled or disabled as expected.
    QAction* action = view.findChild<QAction*>("bumpFeeAction");
    table->selectionModel()->select(index, QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
    action->setEnabled(expectDisabled);
    table->customContextMenuRequested({});
    QCOMPARE(action->isEnabled(), !expectDisabled);

    action->setEnabled(true);
    QString text;
    if (expectError.empty()) {
        ConfirmSend(&text, cancel);
    } else {
        ConfirmMessage(&text, 0ms);
    }
    action->trigger();
    QVERIFY(text.indexOf(QString::fromStdString(expectError)) != -1);
}

//! Simple qt wallet tests.
//
// Test widgets can be debugged interactively calling show() on them and
// manually running the event loop, e.g.:
//
//     sendCoinsDialog.show();
//     QEventLoop().exec();
//
// This also requires overriding the default minimal Qt platform:
//
//     QT_QPA_PLATFORM=xcb     src/qt/test/test_reliquiae-qt  # Linux
//     QT_QPA_PLATFORM=windows src/qt/test/test_reliquiae-qt  # Windows
//     QT_QPA_PLATFORM=cocoa   src/qt/test/test_reliquiae-qt  # macOS
void TestGUI(interfaces::Node& node)
{
    // Set up wallet and chain with 105 blocks (5 mature blocks for spending).
    TestChain100Setup test;
    for (int i = 0; i < 5; ++i) {
        test.CreateAndProcessBlock({}, GetScriptForRawPubKey(test.coinbaseKey.GetPubKey()));
    }
    auto wallet_loader = interfaces::MakeWalletLoader(*test.m_node.chain, *Assert(test.m_node.args));
    test.m_node.wallet_loader = wallet_loader.get();
    node.setContext(&test.m_node);
    const std::shared_ptr<CWallet> wallet = std::make_shared<CWallet>(node.context()->chain.get(), "", gArgs, CreateMockWalletDatabase());
    wallet->LoadWallet();
    wallet->SetWalletFlag(WALLET_FLAG_DESCRIPTORS);
    {
        LOCK(wallet->cs_wallet);
        wallet->SetupDescriptorScriptPubKeyMans();

        // Add the coinbase key
        FlatSigningProvider provider;
        std::string error;
        std::unique_ptr<Descriptor> desc = Parse("combo(" + EncodeSecret(test.coinbaseKey) + ")", provider, error, /* require_checksum=*/ false);
        assert(desc);
        WalletDescriptor w_desc(std::move(desc), 0, 0, 1, 1);
        if (!wallet->AddWalletDescriptor(w_desc, provider, "", false)) assert(false);
        CTxDestination dest = GetDestinationForKey(test.coinbaseKey.GetPubKey(), wallet->m_default_address_type);
        wallet->SetAddressBook(dest, "", "receive");
        wallet->SetLastBlockProcessed(105, node.context()->chainman->ActiveChain().Tip()->GetBlockHash());
    }
    {
        WalletRescanReserver reserver(*wallet);
        reserver.reserve();
        CWallet::ScanResult result = wallet->ScanForWalletTransactions(Params().GetConsensus().hashGenesisBlock, 0 /* block height */, {} /* max height */, reserver, true /* fUpdate */);
        QCOMPARE(result.status, CWallet::ScanResult::SUCCESS);
        QCOMPARE(result.last_scanned_block, node.context()->chainman->ActiveChain().Tip()->GetBlockHash());
        QVERIFY(result.last_failed_block.IsNull());
    }
    wallet->SetBroadcastTransactions(true);

    // Create widgets for sending coins and listing transactions.
    std::unique_ptr<const PlatformStyle> platformStyle(PlatformStyle::instantiate("other"));
    SendCoinsDialog sendCoinsDialog(platformStyle.get());
    TransactionView transactionView(platformStyle.get());
    OptionsModel optionsModel;
    ClientModel clientModel(node, &optionsModel);
    WalletContext& context = *node.walletLoader().context();
    AddWallet(context, wallet);
    WalletModel walletModel(interfaces::MakeWallet(context, wallet), clientModel, platformStyle.get());
    RemoveWallet(context, wallet, /* load_on_start= */ std::nullopt);
    sendCoinsDialog.setModel(&walletModel);
    transactionView.setModel(&walletModel);

    {
        // Check balance in send dialog
        QLabel* balanceLabel = sendCoinsDialog.findChild<QLabel*>("labelBalance");
        QString balanceText = balanceLabel->text();
        int unit = walletModel.getOptionsModel()->getDisplayUnit();
        CAmount balance = valueFor(walletModel.wallet().getBalance(), ::policyAsset);
        QString balanceComparison = BitcoinUnits::formatWithUnit(unit, balance, false, BitcoinUnits::SeparatorStyle::ALWAYS);
        QCOMPARE(balanceText, balanceComparison);
    }

    // Send two transactions, and verify they are added to transaction list.
    TransactionTableModel* transactionTableModel = walletModel.getTransactionTableModel();
    QCOMPARE(transactionTableModel->rowCount({}), 105);
    uint256 txid1 = SendCoins(*wallet.get(), sendCoinsDialog, PKHash(), 5 * COIN, false /* rbf */);
    uint256 txid2 = SendCoins(*wallet.get(), sendCoinsDialog, PKHash(), 10 * COIN, true /* rbf */);
    QCOMPARE(transactionTableModel->rowCount({}), 107);
    QVERIFY(FindTx(*transactionTableModel, txid1).isValid());
    QVERIFY(FindTx(*transactionTableModel, txid2).isValid());

    // Call bumpfee. Test disabled, canceled, enabled, then failing cases.
    BumpFee(transactionView, txid1, true /* expect disabled */, "not BIP 125 replaceable" /* expected error */, false /* cancel */);
    BumpFee(transactionView, txid2, false /* expect disabled */, {} /* expected error */, true /* cancel */);
    BumpFee(transactionView, txid2, false /* expect disabled */, {} /* expected error */, false /* cancel */);
    BumpFee(transactionView, txid2, true /* expect disabled */, "already bumped" /* expected error */, false /* cancel */);

    // Check current balance on OverviewPage
    OverviewPage overviewPage(platformStyle.get());
    overviewPage.setWalletModel(&walletModel);
    QLabel* balanceLabel = overviewPage.findChild<QLabel*>("labelBalance");
    QString balanceText = balanceLabel->text().trimmed();
    int unit = walletModel.getOptionsModel()->getDisplayUnit();
    CAmount balance = valueFor(walletModel.wallet().getBalance(), ::policyAsset);
    QString balanceComparison = BitcoinUnits::formatWithUnit(unit, balance, false, BitcoinUnits::SeparatorStyle::ALWAYS);
    QCOMPARE(balanceText, balanceComparison);

    // Check Request Payment button
    ReceiveCoinsDialog receiveCoinsDialog(platformStyle.get());
    receiveCoinsDialog.setModel(&walletModel);
    auto* address_type = receiveCoinsDialog.findChild<QComboBox*>("addressType");
    QCOMPARE(address_type->count(), 4);
    QVERIFY(address_type->itemText(3).contains("Taproot"));
    QVERIFY(!walletModel.wallet().hybridEnabled());
    RecentRequestsTableModel* requestTableModel = walletModel.getRecentRequestsTableModel();

    // Label input
    QLineEdit* labelInput = receiveCoinsDialog.findChild<QLineEdit*>("reqLabel");
    labelInput->setText("TEST_LABEL_1");

    // Amount input
    BitcoinAmountField* amountInput = receiveCoinsDialog.findChild<BitcoinAmountField*>("reqAmount");
    amountInput->setValue(1);

    // Message input
    QLineEdit* messageInput = receiveCoinsDialog.findChild<QLineEdit*>("reqMessage");
    messageInput->setText("TEST_MESSAGE_1");
    int initialRowCount = requestTableModel->rowCount({});
    QPushButton* requestPaymentButton = receiveCoinsDialog.findChild<QPushButton*>("receiveButton");
    requestPaymentButton->click();
    /* Payment URIs are disabled for Reliquiae-Qt
    QString address;
    for (QWidget* widget : QApplication::topLevelWidgets()) {
        if (widget->inherits("ReceiveRequestDialog")) {

            ReceiveRequestDialog* receiveRequestDialog = qobject_cast<ReceiveRequestDialog*>(widget);
            QCOMPARE(receiveRequestDialog->QObject::findChild<QLabel*>("payment_header")->text(), QString("Payment information"));
            QCOMPARE(receiveRequestDialog->QObject::findChild<QLabel*>("uri_tag")->text(), QString("URI:"));
            QString uri = receiveRequestDialog->QObject::findChild<QLabel*>("uri_content")->text();
            QCOMPARE(uri.count("bitcoin:"), 2);
            QCOMPARE(receiveRequestDialog->QObject::findChild<QLabel*>("address_tag")->text(), QString("Address:"));
            QVERIFY(address.isEmpty());
            address = receiveRequestDialog->QObject::findChild<QLabel*>("address_content")->text();
            QVERIFY(!address.isEmpty());

            QCOMPARE(uri.count("amount=0.00000001"), 2);
            QCOMPARE(receiveRequestDialog->QObject::findChild<QLabel*>("amount_tag")->text(), QString("Amount:"));
            QCOMPARE(receiveRequestDialog->QObject::findChild<QLabel*>("amount_content")->text(), QString::fromStdString("0.00000001 " + CURRENCY_UNIT));

            QCOMPARE(uri.count("label=TEST_LABEL_1"), 2);
            QCOMPARE(receiveRequestDialog->QObject::findChild<QLabel*>("label_tag")->text(), QString("Label:"));
            QCOMPARE(receiveRequestDialog->QObject::findChild<QLabel*>("label_content")->text(), QString("TEST_LABEL_1"));

            QCOMPARE(uri.count("message=TEST_MESSAGE_1"), 2);
            QCOMPARE(receiveRequestDialog->QObject::findChild<QLabel*>("message_tag")->text(), QString("Message:"));
            QCOMPARE(receiveRequestDialog->QObject::findChild<QLabel*>("message_content")->text(), QString("TEST_MESSAGE_1"));
        }
    }
    */

    // Clear button
    QPushButton* clearButton = receiveCoinsDialog.findChild<QPushButton*>("clearButton");
    clearButton->click();
    QCOMPARE(labelInput->text(), QString(""));
    QCOMPARE(amountInput->value(), CAmount(0));
    QCOMPARE(messageInput->text(), QString(""));

    // Check addition to history
    int currentRowCount = requestTableModel->rowCount({});
    QCOMPARE(currentRowCount, initialRowCount+1);

    // Check addition to wallet
    std::vector<std::string> requests = walletModel.wallet().getAddressReceiveRequests();
    QCOMPARE(requests.size(), size_t{1});
    RecentRequestEntry entry;
    CDataStream{MakeUCharSpan(requests[0]), SER_DISK, CLIENT_VERSION} >> entry;
    QCOMPARE(entry.nVersion, int{1});
    QCOMPARE(entry.id, int64_t{1});
    QVERIFY(entry.date.isValid());
    //QCOMPARE(entry.recipient.address, address); ELEMENTS: URI are disabled
    QCOMPARE(entry.recipient.label, QString{"TEST_LABEL_1"});
    QCOMPARE(entry.recipient.amount, CAmount{1});
    QCOMPARE(entry.recipient.message, QString{"TEST_MESSAGE_1"});
    QCOMPARE(entry.recipient.sPaymentRequest, std::string{});
    QCOMPARE(entry.recipient.authenticatedMerchant, QString{});

    // Check Remove button
    QTableView* table = receiveCoinsDialog.findChild<QTableView*>("recentRequestsView");
    table->selectRow(currentRowCount-1);
    QPushButton* removeRequestButton = receiveCoinsDialog.findChild<QPushButton*>("removeRequestButton");
    removeRequestButton->click();
    QCOMPARE(requestTableModel->rowCount({}), currentRowCount-1);

    // Check removal from wallet
    QCOMPARE(walletModel.wallet().getAddressReceiveRequests().size(), size_t{0});
}

} // namespace

void WalletTests::walletTests()
{
#ifdef Q_OS_MAC
    if (QApplication::platformName() == "minimal") {
        // Disable for mac on "minimal" platform to avoid crashes inside the Qt
        // framework when it tries to look up unimplemented cocoa functions,
        // and fails to handle returned nulls
        // (https://bugreports.qt.io/browse/QTBUG-49686).
        QWARN("Skipping WalletTests on mac build with 'minimal' platform set due to Qt bugs. To run AppTests, invoke "
              "with 'QT_QPA_PLATFORM=cocoa test_reliquiae-qt' on mac, or else use a linux or windows build.");
        return;
    }
#endif
    TestGUI(m_node);
}

void WalletTests::otherNetworks()
{
    BasicTestingSetup test{CBaseChainParams::REGTEST};
    m_node.setContext(&test.m_node);
    const auto original = Params().NetworkIDString();
    const auto name = qApp->applicationName();
    const auto restore = qScopeGuard([&] {
        SelectParams(original);
        qApp->setApplicationName(name);
    });
    std::unique_ptr<const PlatformStyle> style(PlatformStyle::instantiate("other"));
    for (const auto& chain : {CBaseChainParams::LIQUID1, std::string{"elementsregtest"}, CBaseChainParams::REGTEST}) {
        SelectParams(chain);
        QScopedPointer<const NetworkStyle> network(NetworkStyle::instantiate(chain));
        qApp->setApplicationName(network->getAppName());
        QCOMPARE(BitcoinUnits::shortName(BitcoinUnits::BTC), QString("LBTC"));
        OverviewPage overview(style.get());
        QVERIFY(!overview.findChild<QFrame*>("protectionPanel"));
        SendCoinsDialog send(style.get());
        QVERIFY(!send.findChild<QLabel*>("paymentTotal"));
        RPCConsole console(m_node, style.get(), nullptr);
        QCOMPARE(console.tabs().size(), size_t{4});
        QVERIFY(!console.findChild<QWidget*>("tab_federation"));
    }
}

void WalletTests::hybridWalletPages()
{
    TestingSetup test{CBaseChainParams::PQTEST, "", {"-keypool=8"}};
    ::policyAsset = Params().GetConsensus().pegged_asset;
    auto loader = interfaces::MakeWalletLoader(*test.m_node.chain, *test.m_node.args);
    test.m_node.wallet_loader = loader.get();
    m_node.setContext(&test.m_node);
    auto& context = *loader->context();
    const auto wallet = std::make_shared<CWallet>(test.m_node.chain.get(), "", gArgs, CreateMockWalletDatabase());
    wallet->LoadWallet();
    wallet->SetWalletFlag(WALLET_FLAG_DESCRIPTORS);
    wallet->m_default_address_type = OutputType::BECH32M;
    wallet->m_fallback_fee = CFeeRate(20000);
    auto adapter = interfaces::MakeWallet(context, wallet);
    QVERIFY(!adapter->hybridEnabled());
    {
        LOCK(wallet->cs_wallet);
        wallet->SetupDescriptorScriptPubKeyMans();
        wallet->SetLastBlockProcessed(0, Params().HashGenesisBlock());
        CTxDestination dest;
        QVERIFY(adapter->getNewDestination(OutputType::BECH32M, "Funding", dest));
        CMutableTransaction funding;
        funding.vin.emplace_back(COutPoint(uint256::ONE, 0));
        funding.vout.emplace_back(::policyAsset, 5 * COIN, GetScriptForDestination(dest));
        QVERIFY(wallet->AddToWallet(MakeTransactionRef(funding), wallet::TxStateConfirmed{Params().HashGenesisBlock(), 0, 1}));
    }
    QVERIFY(adapter->hybridEnabled());
    QVERIFY(!adapter->taprootEnabled());

    // Exercise the same page gates as BitcoinApplication without using desktop settings.
    const auto name = qApp->applicationName();
    const auto previous_style = qApp->styleSheet();
    const auto focus = qApp->styleHints()->tabFocusBehavior();
    const auto restore = qScopeGuard([&] {
        qApp->setApplicationName(name);
        qApp->setStyleSheet(previous_style);
        qApp->styleHints()->setTabFocusBehavior(focus);
    });
    qApp->setApplicationName("Reliquiae");
    Reliquiae::applyAppearance();
    std::unique_ptr<const PlatformStyle> style(PlatformStyle::instantiate("other"));
    OptionsModel options;
    ClientModel client(m_node, &options);
    WalletModel model(std::move(adapter), client, style.get());
    OverviewPage overview(style.get());
    overview.setWalletModel(&model);
    auto* panel = overview.findChild<QFrame*>("protectionPanel");
    QVERIFY(panel);
    QCOMPARE(panel->accessibleName(), QString("Protection"));
    QVERIFY(!panel->accessibleDescription().isEmpty());
    QCOMPARE(overview.findChild<QLabel*>("transport")->text(), QString("Unknown"));
    overview.setClientModel(&client);
    QCOMPARE(overview.findChild<QLabel*>("spendPolicy")->text(), QString("Post-quantum hybrid"));
    QCOMPARE(overview.findChild<QLabel*>("blockPolicy")->text(), QString("Hybrid · 3 of 4"));
    QCOMPARE(overview.findChild<QLabel*>("identities")->text(), QString("No peers"));
    auto* balance = overview.findChild<QLabel*>("labelBalance");
    QVERIFY(balance->text().contains("5.00000000"));
    auto* accessible = QAccessible::queryAccessibleInterface(balance);
    QVERIFY(accessible);
    QCOMPARE(accessible->text(QAccessible::Name), QString("Available balance"));
    QVERIFY(accessible->text(QAccessible::Description).contains("5.00000000 tRLQ"));
    QCOMPARE(overview.findChild<QLabel*>("identities")->accessibleDescription(), QString("No peers"));
    overview.setPrivacy(true);
    QCOMPARE(accessible->text(QAccessible::Description), QString("Balance hidden"));
    QVERIFY(!balance->text().contains("5.00000000"));
    overview.setPrivacy(false);
    QVERIFY(balance->text().contains("5.00000000"));

    ReceiveCoinsDialog receive(style.get());
    receive.setModel(&model);
    auto* type = receive.findChild<QComboBox*>("addressType");
    QCOMPARE(type->count(), 1);
    QCOMPARE(type->currentData().toInt(), int(OutputType::BECH32M));
    QCOMPARE(type->currentText(), QString("Hybrid (Schnorr + ML-DSA-65)"));
    QCOMPARE(type->toolTip(), QString("pqh · v3 · Bech32m"));
    receive.show();
    QCoreApplication::processEvents();
    auto* request = receive.findChild<QLineEdit*>("reqLabel");
    request->setText("Lab transfer");
    request->setFocus();
    QTest::keyClick(request, Qt::Key_Tab);
    auto* create = receive.findChild<QPushButton*>("receiveButton");
    QCOMPARE(receive.focusWidget(), create);
    QTest::keyClick(create, Qt::Key_Space);
    auto* dialog = receive.findChild<ReceiveRequestDialog*>();
    QVERIFY(dialog);
    auto* requests = model.getRecentRequestsTableModel();
    QCOMPARE(requests->rowCount({}), 1);
    const auto address = requests->entry(0).recipient.address;
    QVERIFY(RecentRequestsTableModel::isHybridAddress(address));
    QVERIFY(!RecentRequestsTableModel::isHybridAddress(address.left(20)));
    QCOMPARE(requests->index(0, RecentRequestsTableModel::Type).data().toString(), QString("Hybrid v3"));
    QCOMPARE(dialog->findChild<QLabel*>("address_content")->text(), address);
    QCOMPARE(dialog->findChild<QLabel*>("label_content")->text(), QString("Lab transfer"));
#ifdef USE_QRCODE
    QRImageWidget expected;
    expected.setFixedSize(164, 164);
    QVERIFY(expected.setQR(address));
    auto* qr = dialog->findChild<QRImageWidget*>("qr_code");
    const auto image = qr->exportImage();
    QCOMPARE(image, expected.exportImage());
    QCOMPARE(image.devicePixelRatio(), qr->devicePixelRatioF());
    QVERIFY(image.width() > 120 * qr->devicePixelRatioF());
    QCOMPARE(qr->accessibleDescription(), address);
    for (int y = 0; y < image.height(); ++y) {
        for (int x = 0; x < image.width(); ++x) {
            const auto pixel = image.pixel(x, y);
            QVERIFY(pixel == qRgb(0, 0, 0) || pixel == qRgb(255, 255, 255));
        }
    }
#endif
    if (qApp->platformName() == "offscreen") {
        dialog->findChild<QPushButton*>("btnCopyAddress")->click();
        QCOMPARE(qApp->clipboard()->text(), address);
    }
    QTest::keyClick(dialog, Qt::Key_Escape);
    QTRY_COMPARE(receive.focusWidget(), create);
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    auto* recent = receive.findChild<QTableView*>("recentRequestsView");
    recent->selectRow(0);
    QTest::keyClick(recent, Qt::Key_Return);
    auto* reopened = receive.findChild<ReceiveRequestDialog*>();
    QVERIFY(reopened && reopened->isVisible());
    reopened->reject();
    receive.hide();

    SendCoinsRecipient recipient(address, "Lab transfer", COIN, {});
    QList<SendAssetsRecipient> recipients{SendAssetsRecipient(recipient)};
    wallet::CCoinControl control;
    control.m_feerate = CFeeRate(20000);
    auto preview = model.previewPayment(recipients, control);
    QVERIFY(preview);
    QCOMPARE(preview->vsize, 1596U);
    QVERIFY(!preview->signed_hybrid);
    WalletModelTransaction tx(recipients);
    wallet::BlindDetails blind;
    QCOMPARE(model.prepareTransaction(tx, &blind, control).status, WalletModel::OK);
    const auto payment = tx.payment(model.wallet());
    QVERIFY(payment.signed_hybrid && payment.change);
    QCOMPARE(GetTransactionWeight(*tx.getWtx()), int64_t{6383});
    QCOMPARE(payment.witness_bytes, size_t{5369});
    QCOMPARE(payment.vsize, preview->vsize);
    QCOMPARE(payment.fee, CAmount{31920});
    QCOMPARE(valueFor(payment.total, ::policyAsset), COIN + 31920);

    // Check the actual signed input against its spent program, independently
    // of the receiving address, and fail closed for absent or mismatched data.
    using Desc = TransactionDesc;
    const auto& prevout = tx.getWtx()->vin.front().prevout;
    interfaces::TransactionEvidence evidence;
    QVERIFY(Desc::inspect(evidence, BitcoinUnits::BTC).type == Desc::Input::Unknown);
    evidence.transaction = tx.getWtx();
    evidence.spent_scripts.push_back(model.wallet().getTx(prevout.hash)->vout[prevout.n].scriptPubKey);
    auto facts = Desc::inspect(evidence, BitcoinUnits::BTC);
    QVERIFY(facts.type == Desc::Input::Hybrid && facts.witness);
    QCOMPARE(*facts.witness, quint64{5369});
    QCOMPARE(facts.stack, quint64{5366});
    QCOMPARE(facts.bitmap, 0);
    QVERIFY(facts.fee.contains("0.00031920"));
    CMutableTransaction malformed(*tx.getWtx());
    malformed.witness.vtxinwit.front().scriptWitness.stack.back().pop_back();
    evidence.transaction = MakeTransactionRef(malformed);
    QVERIFY(Desc::inspect(evidence, BitcoinUnits::BTC).type == Desc::Input::Unknown);
    CMutableTransaction mixed(*tx.getWtx());
    mixed.vin.emplace_back(COutPoint(uint256::ONE, 2));
    mixed.vin.back().m_is_pegin = true;
    evidence.transaction = MakeTransactionRef(mixed);
    facts = Desc::inspect(evidence, BitcoinUnits::BTC);
    QVERIFY(facts.type == Desc::Input::Mixed && !facts.witness);
    QCOMPARE(facts.inputs.size(), 2);
    QVERIFY(facts.inputs.back().contains("Peg-in"));
    evidence.transaction = tx.getWtx();
    evidence.spent_scripts.front()->back() ^= 1;
    QVERIFY(Desc::inspect(evidence, BitcoinUnits::BTC).type == Desc::Input::Unknown);
    evidence.spent_scripts.clear();
    evidence.pruned = true;
    QVERIFY(Desc::inspect(evidence, BitcoinUnits::BTC).type == Desc::Input::Pruned);

    recipients.front().fSubtractFeeFromAmount = true;
    const auto subtract = model.previewPayment(recipients, control);
    QVERIFY(subtract);
    QCOMPARE(valueFor(subtract->total, ::policyAsset), COIN);
    recipients.front().asset_amount = 5 * COIN;
    const auto exact = model.previewPayment(recipients, control);
    QVERIFY(exact && !exact->change);
    QCOMPARE(exact->vsize, 1518U);
    QCOMPARE(valueFor(exact->total, ::policyAsset), 5 * COIN);

    SendCoinsDialog send(style.get());
    send.setModel(&model);
    send.pasteEntry(recipient);
    send.show();
    QCoreApplication::processEvents();
    auto* pay = send.findChild<QLineEdit*>("payTo");
    pay->setFocus();
    QTest::keyClick(pay, Qt::Key_Tab);
    QCOMPARE(send.focusWidget(), send.findChild<QToolButton*>("addressBookButton"));
    QTest::keyClick(send.focusWidget(), Qt::Key_Tab);
    QCOMPARE(send.focusWidget(), send.findChild<QToolButton*>("pasteButton"));
    control.Select(tx.getWtx()->vin[0].prevout);
    CoinControlDialog::updateLabels(control, &model, &send);
    QVERIFY(send.findChild<QLabel*>("labelCoinControlBytes")->text().endsWith("1596"));
    send.setPrivacy(true);
    QVERIFY(!send.findChild<QLabel*>("labelBalance")->text().contains("5.00000000"));
    send.setPrivacy(false);
    QTRY_VERIFY(send.findChild<QLabel*>("feeValue")->text().contains("0.00031920"));
    bool reviewed{false};
    QTimer::singleShot(0, &send, [&] {
        auto* review = send.findChild<QDialog*>("confirmPayment");
        if (!review) return;
        QString text;
        for (auto* field : review->findChildren<QLabel*>()) text += field->text();
        auto* cancel = review->findChild<QPushButton*>("cancelPayment");
        const auto* destination = review->findChild<QLabel*>("reviewAddress");
        reviewed = destination && destination->height() >= destination->fontMetrics().height() &&
            destination->width() >= destination->fontMetrics().horizontalAdvance(address) &&
            cancel && cancel->isDefault() && text.contains(address) &&
            text.contains("Both signatures will be made") && text.contains("1.00031920") &&
            text.contains(QLocale().toString(1596) + " vB");
        for (auto* button : review->findChildren<QPushButton*>()) {
            if (button->property("primary").toBool() && button->isEnabled()) reviewed = false;
        }
        QTest::keyClick(review, Qt::Key_Return);
        if (review->isVisible()) {
            reviewed = false;
            review->reject();
        }
    });
    send.findChild<QPushButton*>("sendButton")->click();
    QVERIFY(reviewed);
    QCOMPARE(model.getTransactionTableModel()->rowCount({}), 1);

    // A validation error is visible text, separate from the payment message.
    send.clear();
    auto* invalid = qobject_cast<SendCoinsEntry*>(send.findChild<QVBoxLayout*>("entries")->itemAt(0)->widget());
    QVERIFY(invalid);
    QVERIFY(!invalid->validate(m_node));
    auto* error = invalid->findChild<QLabel*>("errorMessage");
    QVERIFY(error && !error->isHidden() && !error->text().isEmpty());
    QVERIFY(invalid->getValue().message.isEmpty());
    invalid->setAddress(address);
    QVERIFY(error->isHidden());

    // Clearing or removing the first recipient must leave Add recipient usable.
    send.addEntry();
    auto* entries = send.findChild<QVBoxLayout*>("entries");
    QCOMPARE(entries->count(), 2);
    auto* first = qobject_cast<SendCoinsEntry*>(entries->itemAt(0)->widget());
    first->removeEntry(first);
    QCOMPARE(entries->count(), 1);
    send.clear();
    QCOMPARE(send.findChild<QLabel*>("paymentTotal")->text(), QString("Unavailable"));
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    send.findChild<QPushButton*>("addButton")->click();
    QCOMPARE(entries->count(), 2);

    const auto snapshot = m_node.getFederation();
    QCOMPARE(snapshot.members, size_t{4});
    QCOMPARE(snapshot.threshold, 3U);
    QCOMPARE(snapshot.blocks.size(), size_t{1});
    QVERIFY(!snapshot.blocks.front().certificate);
    QVERIFY(!m_node.getTransactionEvidence(tx.getWtx(), uint256::ONE, 0).block.certificate);
    TransactionView history(style.get());
    history.setModel(&model);
    auto* table = history.findChild<QTableView*>("transactionView");
    QVERIFY(table);
    using M = TransactionTableModel;
    QCOMPARE(table->model()->columnCount(), int(M::Signers) + 1);
    auto index = table->model()->index(0, M::Signers);
    QTRY_VERIFY(index.data(M::FactsRole).isValid());
    QVERIFY(!index.data(M::CertificateRole).isValid());
    QCOMPARE(index.data().toString(), QString("Unavailable"));
    QCOMPARE(index.data(M::DepthRole).toLongLong(), qint64{1});
    QCOMPARE(index.data(M::BlockHashRole).toString(), QString::fromStdString(Params().HashGenesisBlock().GetHex()));
    history.setPrivacy(true);
    {
        TransactionDescDialog detail(index, &history);
        for (auto* field : detail.findChildren<QLabel*>()) QVERIFY(!field->text().contains("5.00000000"));
        detail.reject();
    }
    table->selectRow(0);
    QTest::keyClick(table, Qt::Key_Return);
    auto* opened = history.findChild<TransactionDescDialog*>("transactionDetail");
    QVERIFY(opened && opened->isVisible());
    QTest::keyClick(opened, Qt::Key_Escape);
    QVERIFY(!opened->isVisible());

    // A wallet notification can change status even without a new tip.
    {
        LOCK(wallet->cs_wallet);
        auto& funding = wallet->mapWallet.at(prevout.hash);
        funding.m_state = wallet::TxStateInactive{};
    }
    model.getTransactionTableModel()->updateTransaction(QString::fromStdString(prevout.hash.GetHex()), CT_UPDATED, true);
    QCOMPARE(index.data(M::DepthRole).toLongLong(), qint64{0});
    QCOMPARE(index.data().toString(), QString("Pending"));
    QVERIFY(!index.data(M::BlockHashRole).isValid());
    QVERIFY(!index.data(M::CertificateRole).isValid());

    RPCConsole console(m_node, style.get(), nullptr);
    QCOMPARE(console.tabs().size(), size_t{5});
    auto* tabs = console.findChild<QTabWidget*>("tabWidget");
    QVERIFY(tabs);
    for (const auto tab : console.tabs()) {
        console.setTabFocus(tab);
        QCOMPARE(tabs->currentIndex(), int(tab));
        QVERIFY(!console.tabShortcut(tab).isEmpty());
    }
    QCOMPARE(tabs->currentWidget()->objectName(), QString("tab_federation"));
    auto* members = console.findChild<QTableView*>("memberTable");
    QVERIFY(members);
    auto* peers = console.findChild<QTableView*>("peerWidget");
    QCOMPARE(peers->accessibleName(), QString("Connected peers"));
    QVERIFY(!peers->accessibleDescription().isEmpty());
    const auto tables = tabs->currentWidget()->findChildren<QTableView*>();
    QCOMPARE(tables.size(), 3);
    for (auto* view : tables) {
        QVERIFY(!view->accessibleName().isEmpty());
        QVERIFY(!view->accessibleDescription().isEmpty());
        QVERIFY(!view->tabKeyNavigation());
    }
    console.resize(1024, 700);
    console.show();
    QCoreApplication::processEvents();
    members->setFocus();
    QTest::keyClick(members, Qt::Key_Tab);
    QCOMPARE(console.focusWidget()->accessibleName(), QString("Latest ten blocks"));
    QTest::keyClick(console.focusWidget(), Qt::Key_Tab);
    QCOMPARE(console.focusWidget()->accessibleName(), QString("Previous ten blocks"));
    console.setTabFocus(RPCConsole::TabTypes::PEERS);
    QCOMPARE(console.focusWidget(), peers);
    auto* bar = tabs->tabBar();
    bar->setFocus();
    bar->setCurrentIndex(0);
    for (int i = 1; i < tabs->count(); ++i) {
        QTest::keyClick(bar, Qt::Key_Right);
        QCOMPARE(tabs->currentIndex(), i);
        QCOMPARE(console.focusWidget(), bar);
    }
    QCOMPARE(members->model()->rowCount(), 4);
    for (int i = 0; i < 4; ++i) QCOMPARE(members->model()->index(i, 1).data().toString(), QString("Unknown"));
    QVERIFY(!console.findChild<QToolButton*>("clearButton")->shortcut().isEmpty());

    CMutableTransaction unresolved(*tx.getWtx());
    unresolved.vin[0].prevout.hash.SetNull();
    tx.setWtx(MakeTransactionRef(unresolved));
    QVERIFY(tx.payment(model.wallet()).inputs == WalletModelTransaction::Payment::Inputs::Unknown);
    unresolved.vin[0].m_is_pegin = true;
    tx.setWtx(MakeTransactionRef(unresolved));
    QVERIFY(tx.payment(model.wallet()).inputs == WalletModelTransaction::Payment::Inputs::Peg);
}

void WalletTests::certificateReorg()
{
    TestingSetup test{CBaseChainParams::PQTEST};
    ::policyAsset = Params().GetConsensus().pegged_asset;
    m_node.setContext(&test.m_node);
    CBlockIndex::SetNodeContext(&test.m_node);
    auto& chainman = *test.m_node.chainman;
    auto& state = chainman.ActiveChainstate();
    auto block = node::BlockAssembler(state, *test.m_node.mempool, Params()).CreateNewBlock(CScript() << OP_TRUE)->block;
    {
        LOCK(cs_main);
        unsigned int nonce{0};
        node::IncrementExtraNonce(&block, chainman.ActiveChain().Tip(), nonce);
    }
    const auto& params = Params().GetConsensus();
    // Public C2a fixtures. Keep the coinbase and height identical across
    // forks, changing the header and the actual subset of signers.
    auto connectBlock = [&](uint8_t bitmap) {
        const auto digest = hybrid_block::SignatureHash(block, params.hashGenesisBlock, params.block_federation->chain_id);
        auto& stack = block.m_signblock_witness.stack;
        stack = {{bitmap}};
        for (int i = 0; i < 4; ++i) {
            if (!(bitmap & (1 << i))) continue;
            pq::SigningKey key{};
            pq::Key scalar{};
            scalar.back() = 20 + i;
            key.schnorr.Set(scalar.begin(), scalar.end(), true);
            key.ml_seed.front() = 100 + i;
            stack.emplace_back(64);
            stack.emplace_back(hybrid::ML_SIGNATURE_BYTES);
            QVERIFY(key.Sign(digest, hybrid_block::TAG, stack[stack.size() - 2], stack.back()));
        }
        QVERIFY(chainman.ProcessNewBlock(Params(), std::make_shared<const CBlock>(block), true, nullptr));
        QCOMPARE(m_node.getBestBlockHash(), block.GetHash());
    };
    connectBlock(0x0b);
    const auto original = block.GetHash();
    auto evidence = m_node.getTransactionEvidence(block.vtx.front(), original, 1);
    QVERIFY(evidence.block.certificate);
    QCOMPARE(evidence.block.certificate->bitmap, uint8_t{0x0b});
    QCOMPARE(evidence.block.certificate->bytes, size_t{10134});
    auto* old = WITH_LOCK(cs_main, return chainman.ActiveChain().Tip());
    BlockValidationState validation;
    QVERIFY(state.InvalidateBlock(validation, old));
    QVERIFY(!m_node.getTransactionEvidence(block.vtx.front(), original, 1).block.certificate);
    ++block.nTime;
    connectBlock(0x07);
    QVERIFY(!m_node.getTransactionEvidence(block.vtx.front(), original, 1).block.certificate);
    evidence = m_node.getTransactionEvidence(block.vtx.front(), block.GetHash(), 1);
    QVERIFY(evidence.block.certificate);
    QCOMPARE(evidence.block.certificate->bitmap, uint8_t{7});
    const auto federation = m_node.getFederation();
    QVERIFY(federation.blocks.front().certificate);
    QCOMPARE(federation.blocks.front().certificate->bitmap, uint8_t{7});
}

void WalletTests::walletEncryption()
{
    TestingSetup test{CBaseChainParams::PQTEST, "", {"-keypool=4"}};
    ::policyAsset = Params().GetConsensus().pegged_asset;
    auto loader = interfaces::MakeWalletLoader(*test.m_node.chain, *test.m_node.args);
    test.m_node.wallet_loader = loader.get();
    m_node.setContext(&test.m_node);
    const auto wallet = std::make_shared<CWallet>(test.m_node.chain.get(), "Lab wallet", gArgs, CreateMockWalletDatabase());
    wallet->LoadWallet();
    wallet->SetWalletFlag(WALLET_FLAG_DESCRIPTORS);
    {
        LOCK(wallet->cs_wallet);
        wallet->SetupDescriptorScriptPubKeyMans();
        wallet->SetLastBlockProcessed(0, Params().HashGenesisBlock());
    }
    const auto name = qApp->applicationName();
    const auto restore = qScopeGuard([&] { qApp->setApplicationName(name); });
    qApp->setApplicationName("Reliquiae");
    std::unique_ptr<const PlatformStyle> style(PlatformStyle::instantiate("other"));
    OptionsModel options;
    ClientModel client(m_node, &options);
    WalletModel model(interfaces::MakeWallet(*loader->context(), wallet), client, style.get());
    const QString secret = QUuid::createUuid().toString();
    AskPassphraseDialog encrypt(AskPassphraseDialog::Encrypt, nullptr);
    encrypt.setModel(&model);
    encrypt.show();
    auto* first = encrypt.findChild<QLineEdit*>("passEdit2");
    auto* repeat = encrypt.findChild<QLineEdit*>("passEdit3");
    auto* reveal = encrypt.findChild<QCheckBox*>("toggleShowPasswordButton");
    auto* submit = encrypt.findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Ok);
    auto* guidance = encrypt.findChild<QLabel*>("backupGuidance");
    QVERIFY(guidance && guidance->text().contains("new backup"));
    QVERIFY(guidance->text().contains("identity file stays unencrypted"));
    QVERIFY(encrypt.windowTitle().endsWith(Reliquiae::SUFFIX));
    QCOMPARE(submit->text(), QString("Encrypt wallet"));
    QVERIFY(!submit->isEnabled());
    QCOMPARE(first->echoMode(), QLineEdit::Password);
    QTest::keyClick(first, Qt::Key_CapsLock);
    QVERIFY(!encrypt.findChild<QLabel*>("capsLabel")->text().isEmpty());
    QTest::keyClick(first, Qt::Key_CapsLock);
    first->setText(secret);
    repeat->setText("different");
    QVERIFY(!submit->isEnabled());
    reveal->click();
    QCOMPARE(repeat->echoMode(), QLineEdit::Normal);
    repeat->setText(secret);
    QVERIFY(submit->isEnabled());
    ConfirmMessage(nullptr, 0ms); // confirmation defaults to Cancel
    submit->click();
    QCOMPARE(model.getEncryptionStatus(), WalletModel::Unencrypted);
    QVERIFY(first->text().isEmpty() && repeat->text().isEmpty());
    QCOMPARE(first->echoMode(), QLineEdit::Password);

    encrypt.show();
    first->setText(secret);
    repeat->setText(secret);
    QString result;
    QTimer::singleShot(0, [&] {
        auto* confirm = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
        QVERIFY(confirm);
        confirm->button(QMessageBox::Yes)->click();
        ConfirmMessage(&result, 0ms);
    });
    submit->click();
    QCOMPARE(encrypt.result(), int(QDialog::Accepted));
    QVERIFY(result.contains("Backup Wallet"));
    QCOMPARE(model.getEncryptionStatus(), WalletModel::Locked);
    CTxDestination cached;
    QVERIFY(model.wallet().getNewDestination(OutputType::BECH32M, "Cached", cached));

    AskPassphraseDialog unlock(AskPassphraseDialog::Unlock, nullptr);
    unlock.setModel(&model);
    unlock.show();
    auto* pass = unlock.findChild<QLineEdit*>("passEdit1");
    QVERIFY(pass->isVisible());
    QVERIFY(unlock.findChild<QLineEdit*>("passEdit2")->isHidden());
    pass->setText("different");
    ConfirmMessage(nullptr, 0ms);
    unlock.accept();
    QVERIFY(pass->text().isEmpty());
    QCOMPARE(model.getEncryptionStatus(), WalletModel::Locked);
    unlock.reject();
    QVERIFY(!model.requestUnlock().isValid());
    connect(&model, &WalletModel::requireUnlock, &unlock, [&] {
        pass->setText(secret);
        unlock.accept();
    });
    {
        const auto context = model.requestUnlock();
        QVERIFY(context.isValid());
        QCOMPARE(model.getEncryptionStatus(), WalletModel::Unlocked);
    }
    QCOMPARE(model.getEncryptionStatus(), WalletModel::Locked);
}

void WalletTests::pegDialogs()
{
    TestingSetup test{CBaseChainParams::PQTEST, "", {"-keypool=4", "-validatepegin=0"}};
    ::policyAsset = Params().GetConsensus().pegged_asset;
    auto loader = interfaces::MakeWalletLoader(*test.m_node.chain, *test.m_node.args);
    test.m_node.wallet_loader = loader.get();
    m_node.setContext(&test.m_node);
    const auto wallet = std::make_shared<CWallet>(test.m_node.chain.get(), "Peg wallet", gArgs, CreateMockWalletDatabase());
    wallet->LoadWallet();
    wallet->SetWalletFlag(WALLET_FLAG_DESCRIPTORS);
    wallet->m_default_address_type = OutputType::BECH32M;
    wallet->m_fallback_fee = CFeeRate(20000);
    auto adapter = interfaces::MakeWallet(*loader->context(), wallet);
    CTxDestination dest;
    {
        LOCK(wallet->cs_wallet);
        wallet->SetupDescriptorScriptPubKeyMans();
        wallet->SetLastBlockProcessed(0, Params().HashGenesisBlock());
        QVERIFY(adapter->getNewDestination(OutputType::BECH32M, "", dest));
        CMutableTransaction funding;
        funding.vin.emplace_back(COutPoint(uint256::ONE, 0));
        funding.vout.emplace_back(::policyAsset, 2 * COIN, GetScriptForDestination(dest));
        QVERIFY(wallet->AddToWallet(MakeTransactionRef(funding), wallet::TxStateConfirmed{Params().HashGenesisBlock(), 0, 1}));
    }
    const auto name = qApp->applicationName();
    const auto restore = qScopeGuard([&] { qApp->setApplicationName(name); });
    qApp->setApplicationName("Reliquiae");
    std::unique_ptr<const PlatformStyle> style(PlatformStyle::instantiate("other"));
    OptionsModel options;
    ClientModel client(m_node, &options);
    WalletModel model(std::move(adapter), client, style.get());
    WalletFrame frame(style.get(), nullptr);
    QMenu menu;
    addPegActions(&menu, &frame);
    menu.aboutToShow();
    QVERIFY(menu.actions()[0]->text().contains("Parent validation is off"));
    QVERIFY(!menu.actions()[1]->isVisible() && !menu.actions()[2]->isVisible());
    QVERIFY(!Peg::disabledReason(&model).isEmpty());

    const auto script = GetScriptForDestination(dest);
    const auto pair = Peg::contractFor(script);
    QVERIFY(pair.address.startsWith("bcrt1q"));
    {
        DepositDialog deposit(model, nullptr, script);
        QCOMPARE(deposit.findChild<QLabel*>("contractAddress")->text(), pair.address);
        QVERIFY(deposit.windowTitle().endsWith(Reliquiae::SUFFIX));
    }
    DepositDialog deposit(model, nullptr);
    QCOMPARE(deposit.findChild<QLabel*>("contractAddress")->text(), pair.address);
    Peg::Claim claim;
    claim.contract = pair;
    claim.destination = QString::fromStdString(EncodeDestination(dest));
    claim.depth = 8;
    claim.required = 10;
    claim.amount = 2 * COIN;
    claim.fee = 32360;
    deposit.showClaim(claim);
    auto* action = deposit.findChild<QPushButton*>("pegAction");
    QCOMPARE(action->text(), QString("Check again"));
    QVERIFY(deposit.findChild<QLabel*>("parentDepth")->text().contains("8 of 10"));
    claim.depth = 10;
    deposit.showClaim(claim);
    QCOMPARE(action->text(), QString("Check again")); // Depth alone is insufficient.
    claim.mature = true;
    deposit.showClaim(claim);
    QCOMPARE(action->text(), QString("Sign and claim"));
    const auto text = [](const QWidget& dialog) {
        QString result;
        for (auto* field : dialog.findChildren<QLabel*>()) result += field->text();
        return result;
    };
    QVERIFY(text(deposit).contains("1.99967640 tRLQ"));
    QVERIFY(text(deposit).contains("classical 3-of-4 multisig"));

    WithdrawDialog withdrawal(model, nullptr);
    withdrawal.show();
    auto* address = withdrawal.findChild<QLineEdit*>("burnAddress");
    auto* amount = withdrawal.findChild<QLineEdit*>("burnAmount");
    auto* review = withdrawal.findChild<QPushButton*>("pegAction");
    amount->setText("0.50000000");
    address->setText(pair.address); // P2WSH is not a payout destination.
    QTRY_VERIFY(text(withdrawal).contains("P2WPKH or P2TR"));
    QVERIFY(!review->isEnabled());
    address->setText(QString::fromStdString(EncodeParentDestination(WitnessV0KeyHash{})));
    amount->setText("0.00001000");
    QTRY_VERIFY(text(withdrawal).contains("minimum payout"));
    amount->setText("0.50000000");
    QTRY_VERIFY(review->isEnabled());
    QVERIFY(text(withdrawal).contains("0.00032380 tRLQ"));
    QVERIFY(text(withdrawal).contains("0.00001000 regtest BTC"));
    QVERIFY(text(withdrawal).contains("0.49999000 regtest BTC"));
    QVERIFY(text(withdrawal).contains("A burn does not guarantee a payout."));
    bool cancelled{false};
    QTimer::singleShot(0, &withdrawal, [&] {
        auto* confirm = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
        if (!confirm) return;
        cancelled = confirm->defaultButton() == confirm->button(QMessageBox::Cancel) &&
            confirm->text().contains("irreversible") && confirm->text().contains(address->text());
        confirm->reject();
    });
    review->click();
    QVERIFY(cancelled);
    QCOMPARE(model.wallet().getWalletTxs().size(), size_t{1});
    address->setText(QString::fromStdString(EncodeParentDestination(WitnessV1Taproot{})));
    QCOMPARE(address->text().size(), 64);
    QTRY_VERIFY(review->isEnabled());
    QVERIFY(address->width() >= address->fontMetrics().horizontalAdvance(address->text()) + 26);
    Peg::Status state{false, "Unpaid · Deposit unspent"};
    withdrawal.showStatus(state);
    QCOMPARE(withdrawal.findChild<QLabel*>("certification")->text(), QString("Not yet certified"));
    state.certified = true;
    withdrawal.showStatus(state);
    QCOMPARE(withdrawal.findChild<QLabel*>("certification")->text(), QString("Certified"));
    QCOMPARE(withdrawal.findChild<QLabel*>("payout")->text(), state.payout);
    state.certified = false;
    state.payout = "Matching Bitcoin payment confirmed";
    withdrawal.showStatus(state);
    QCOMPARE(withdrawal.findChild<QLabel*>("certification")->text(), QString("Not yet certified"));
    QCOMPARE(withdrawal.findChild<QLabel*>("payout")->text(), state.payout);
}
