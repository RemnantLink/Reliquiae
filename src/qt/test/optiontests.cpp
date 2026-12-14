// Copyright (c) 2018 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <chainparams.h>
#include <qt/bitcoin.h>
#include <qt/bitcoinunits.h>
#include <qt/guiutil.h>
#include <qt/federationtab.h>
#include <qt/peertablemodel.h>
#include <qt/intro.h>
#include <qt/modaloverlay.h>
#include <qt/networkstyle.h>
#include <qt/optionsdialog.h>
#include <qt/reliquiaestyle.h>
#include <qt/test/optiontests.h>
#include <qt/utilitydialog.h>
#include <test/util/setup_common.h>
#include <util/system.h>

#include <QAccessible>
#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QLabel>
#include <QLineEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QScopeGuard>
#include <QSpinBox>
#include <QStyleHints>
#include <QTabBar>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QSettings>
#include <QTest>
#include <QToolButton>

#include <univalue.h>

//! Entry point for BitcoinApplication tests.
void OptionTests::optionTests()
{
    // Test regression https://github.com/bitcoin/bitcoin/issues/24457. Ensure
    // that setting integer prune value doesn't cause an exception to be thrown
    // in the OptionsModel constructor
    gArgs.LockSettings([&](util::Settings& settings) {
        settings.forced_settings.erase("prune");
        settings.rw_settings["prune"] = 3814;
    });
    gArgs.WriteSettingsFile();
    OptionsModel{};
    gArgs.LockSettings([&](util::Settings& settings) {
        settings.rw_settings.erase("prune");
    });
    gArgs.WriteSettingsFile();
}

void OptionTests::displayUnits()
{
    const auto original = Params().NetworkIDString();
    const auto restore = qScopeGuard([&] { SelectParams(original); });
    for (const auto& chain : {CBaseChainParams::MAIN, CBaseChainParams::TESTNET, CBaseChainParams::SIGNET,
                              CBaseChainParams::REGTEST, std::string{"elementsregtest"}, CBaseChainParams::LIQUID1, CBaseChainParams::LIQUID1TEST,
                              CBaseChainParams::LIQUIDTESTNET,
                              std::string{"reliquiae-pqtest-extra"}, CBaseChainParams::PQTEST}) {
        SelectParams(chain);
        QScopedPointer<const NetworkStyle> network(NetworkStyle::instantiate(chain));
        BitcoinUnits model(nullptr);
        const bool pq = chain == CBaseChainParams::PQTEST;
        QVERIFY(!network->getAppIcon().isNull());
        QCOMPARE(network->getAppName() == "Reliquiae", pq);
        QCOMPARE(network->getTitleAddText() == Reliquiae::SUFFIX, pq);
        const QString ticker = pq ? "tRLQ" : "LBTC";
        QCOMPARE(model.rowCount({}), 4);
        QCOMPARE(model.index(0).data().toString(), ticker);
        QCOMPARE(BitcoinUnits::shortName(BitcoinUnits::BTC), ticker);
        QCOMPARE(BitcoinUnits::shortName(BitcoinUnits::SAT), QString(pq ? "sat-tRLQ" : "Lsat"));
        QCOMPARE(BitcoinUnits::shortName(BitcoinUnits::uBTC), QString(pq ? "μ-tRLQ" : "Lbits"));
        QCOMPARE(BitcoinUnits::getAmountColumnTitle(0), "Amount (" + ticker + ")");
        QCOMPARE(BitcoinUnits::formatWithUnit(0, -1), "-0.00000001 " + ticker);
        CAmount amount{};
        QVERIFY(BitcoinUnits::parse(0, "1.00000001", &amount));
        QCOMPARE(amount, COIN + 1);
        QVERIFY(!BitcoinUnits::parse(0, "0.000000001", &amount));
        if (pq) {
            const CAsset other{uint256S("1234")};
            const auto style = BitcoinUnits::SeparatorStyle::STANDARD;
            QCOMPARE(GUIUtil::formatAssetAmount(Params().GetConsensus().pegged_asset, COIN, 0, style), QString("1.00000000 tRLQ"));
            QCOMPARE(GUIUtil::formatAssetAmount(other, COIN, 0, style), "1 " + QString::fromStdString(other.GetHex()));
        }
    }
}

void OptionTests::customUnitLabel()
{
    const auto original = Params().NetworkIDString();
    const auto restore = qScopeGuard([&] {
        gArgs.LockSettings([](util::Settings& settings) { settings.forced_settings.erase("defaultpeggedassetname"); });
        SelectParams(original);
    });
    QVERIFY(!gArgs.IsArgSet("-defaultpeggedassetname"));
    gArgs.ForceSetArg("-defaultpeggedassetname", "Sample");
    SelectParams(CBaseChainParams::PQTEST);
    QCOMPARE(BitcoinUnits::shortName(BitcoinUnits::BTC), QString("tRLQ"));
    SelectParams("reliquiae-pqtest-extra");
    QCOMPARE(BitcoinUnits::shortName(BitcoinUnits::BTC), QString("Sample"));
    QCOMPARE(BitcoinUnits::longName(BitcoinUnits::mBTC), QString("m-Sample"));
}

void OptionTests::networkStatus()
{
    const auto title = Reliquiae::title("Reliquiae - Lab wallet");
    QVERIFY(title.endsWith("reliquiae-pqtest · Test network · No real value"));
    QCOMPARE(Reliquiae::title(title), title);
    QCOMPARE(Reliquiae::metrics({1024, 700}).side, 28);
    QCOMPARE(Reliquiae::metrics({1280, 800}).side, 49);
    Reliquiae::Status node(false);
    QVERIFY(node.encryption->isHidden());
    node.setTip(42, false, 0.125, "Catching up");
    QCOMPARE(node.block->text(), QString("Block 42"));
    QCOMPARE(node.sync->text(), QString("Syncing · 12.5%"));
    node.setTip(43, true, 1, "Up to date");
    QCOMPARE(node.sync->text(), QString("Synced"));
    node.setConnections(0, true);
    QCOMPARE(node.connections->text(), QString("0 connections"));
    node.setConnections(1, true);
    QCOMPARE(node.connections->text(), QString("1 connection"));
    node.setConnections(0, false);
    QCOMPARE(node.connections->text(), QString("Network disabled"));
    QCOMPARE(node.connections->accessibleName(), node.connections->text());
    QCOMPARE(node.block->accessibleName(), node.block->text());
    QCOMPARE(node.sync->accessibleName(), node.sync->text());
    for (auto* item : node.findChildren<QToolButton*>()) {
        auto* accessible = QAccessible::queryAccessibleInterface(item);
        QVERIFY(accessible);
        QVERIFY(!accessible->text(QAccessible::Name).isEmpty());
        QVERIFY(!accessible->text(QAccessible::Description).isEmpty());
        QVERIFY(item->focusPolicy() & Qt::TabFocus);
    }
    QScopedPointer<QWidget> header(Reliquiae::header(false));
    auto* mark = header->findChild<QLabel*>("brandMark");
    QCOMPARE(GUIUtil::GetImage(mark).size(), mark->size() * mark->devicePixelRatioF());
    auto* flask = header->findChild<QLabel*>("testFlask");
    QCOMPARE(GUIUtil::GetImage(flask).width(), qRound(16 * flask->devicePixelRatioF()));
}

void OptionTests::peerSessions()
{
    using M = PeerTableModel;
    CNodeStats peer{};
    peer.transport_protocol_type = "detecting";
    peer.nVersion = 70016;
    QCOMPARE(M::identity(peer), QString("Pending"));
    peer.transport_protocol_type = "xwing-v1";
    peer.pq = true;
    peer.pq_identity = std::string(64, 'a');
    QCOMPARE(M::sessionColumn(peer, M::PQ), QString("Yes"));
    QCOMPARE(M::sessionColumn(peer, M::Transport), QString("xwing-v1"));
    QCOMPARE(M::identity(peer), QString("None"));
    QCOMPARE(Reliquiae::abbreviated(QString::fromStdString(peer.pq_identity)), QString("aaaaaaaaaaaa…aaaaaaaaaa"));
    peer.pq_verified = true;
    QCOMPARE(M::identity(peer), QString("Verified"));
    peer.nVersion = 0;
    QCOMPARE(M::identity(peer), QString("Pending"));
    peer.nVersion = 70016;
    peer.pq_verified = false;
    peer.pq_identity.clear();
    QCOMPARE(M::identity(peer), QString("None"));
}

void OptionTests::federationReorg()
{
    using namespace interfaces;
    FederationBlockModel model;
    FederationSnapshot snapshot;
    snapshot.blocks = {{uint256::ONE, 2, FederationCertificate{0x0d, 10134}},
                       {uint256S("03"), 1, {}}, {uint256{}, 0, {}}};
    QVERIFY(model.replace(uint256::ONE, snapshot));
    QCOMPARE(model.index(0, 1).data(Qt::AccessibleTextRole).toString(), QString("Signed"));
    QCOMPARE(model.index(0, 2).data(Qt::AccessibleTextRole).toString(), QString("Skipped"));
    QCOMPARE(model.index(1, 2).data().toString(), QString("Unknown"));
    QCOMPARE(model.index(2, 1).data().toString(), QString("Genesis"));
    QCOMPARE(Reliquiae::signerSlots(0x0d), QString("0, 2, 3"));
    auto replacement = snapshot;
    replacement.blocks[0] = {uint256S("02"), 2, FederationCertificate{0x0e, 10134}};
    QVERIFY(model.replace(uint256S("02"), replacement));
    QVERIFY(!model.replace(uint256S("02"), snapshot));
    QCOMPARE(model.index(0, 1).data(Qt::AccessibleTextRole).toString(), QString("Skipped"));
    QCOMPARE(model.index(0, 2).data(Qt::AccessibleTextRole).toString(), QString("Signed"));
    QVERIFY(model.replace(uint256S("02"), {}));
    QCOMPARE(model.rowCount(), 0);
}

namespace {
struct PqPreferences {
    const std::string chain{Params().NetworkIDString()};
    const QString application{qApp->applicationName()};
    const QString style{qApp->styleSheet()};
    const Qt::TabFocusBehavior focus{qApp->styleHints()->tabFocusBehavior()};
    util::Settings saved;

    PqPreferences()
    {
        gArgs.LockSettings([&](util::Settings& settings) {
            saved = settings;
            settings.forced_settings.clear();
        });
        SelectParams(CBaseChainParams::PQTEST);
        qApp->setApplicationName("Reliquiae");
        QSettings().clear();
    }

    ~PqPreferences()
    {
        QSettings().clear();
        qApp->setApplicationName(application);
        qApp->setStyleSheet(style);
        qApp->styleHints()->setTabFocusBehavior(focus);
        gArgs.LockSettings([&](util::Settings& settings) { settings = saved; });
        SelectParams(chain);
    }
};
} // namespace

void OptionTests::brandArtwork()
{
    PqPreferences preferences;
    QScopedPointer<const NetworkStyle> network(NetworkStyle::instantiate(CBaseChainParams::PQTEST));
    QScopedPointer<QWidget> header(Reliquiae::header(false));
    auto* mark = header->findChild<QLabel*>("brandMark");
    QVERIFY(mark);
    const QColor navy("#01163a");
    HelpMessageDialog about(nullptr, true);
    auto* logo = about.findChild<QLabel*>("aboutLogo");
    QVERIFY(logo);
    for (bool dark : {false, true, false}) {
        QSettings().setValue("appearance", dark ? "dark" : "light");
        Reliquiae::applyAppearance();
        const auto corner = dark ? QColor(Qt::transparent) : navy;
        QCOMPARE(GUIUtil::GetImage(mark).pixelColor(0, 0), corner);
        for (int size : {16, 32, 64}) {
            const auto icon = network->getTrayAndWindowIcon().pixmap(size).toImage();
            QCOMPARE(icon.width(), qRound(size * icon.devicePixelRatio()));
            QCOMPARE(icon.pixelColor(0, 0), corner);
            if (!dark && icon.width() == 16) {
                QCOMPARE(icon, QImage(":/icons/reliquiae-16").convertToFormat(icon.format()));
            }
            QCOMPARE(network->getAppIcon().pixmap(size).toImage().pixelColor(0, 0), navy);
            // Both strokes must survive downsampling, without the accent tint.
            bool cyan{false}, teal{false};
            for (int y = 0; y < icon.height(); ++y) {
                for (int x = 0; x < icon.width(); ++x) {
                    const auto pixel = icon.pixelColor(x, y);
                    if (pixel.alpha() < 128 || pixel.green() < 130) continue;
                    cyan |= pixel.blue() > pixel.green();
                    teal |= pixel.blue() < pixel.green();
                }
            }
            QVERIFY(cyan && teal);
        }
        const auto wordmark = GUIUtil::GetImage(logo);
        QCOMPARE(wordmark.width(), qRound(logo->width() * logo->devicePixelRatioF()));
        QCOMPARE(wordmark.pixelColor(0, 0).alpha(), 0);
        // Sample the upright of the first letter.
        QCOMPARE(wordmark.pixelColor(wordmark.width() / 4, wordmark.height() / 2), dark ? QColor(Qt::white) : navy);
    }
}

void OptionTests::setupDirectory()
{
    PqPreferences preferences;
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    Intro intro(nullptr, 12, 1);
    intro.setDataDirectory(dir.path());
    auto* next = intro.findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Ok);
    auto* space = intro.findChild<QLabel*>("freeSpace");
    auto* prune = intro.findChild<QCheckBox*>("prune");
    auto* target = intro.findChild<QSpinBox*>("pruneGB");
    QVERIFY(intro.windowTitle().endsWith(Reliquiae::SUFFIX));
    QTRY_VERIFY(next->isEnabled());
    if (prune->isChecked()) prune->click();
    QVERIFY(space->text().contains("13 GB"));
    prune->click();
    target->setValue(3);
    QCOMPARE(intro.getPruneMiB(), PruneGBtoMiB(3));
    QVERIFY(space->text().contains("4 GB"));

    QFile file(dir.filePath("file"));
    QVERIFY(file.open(QIODevice::WriteOnly));
    intro.setDataDirectory(file.fileName());
    intro.setStatus(dir.path(), 0, {}, 100 * GB_BYTES); // late reply for previous path
    QVERIFY(!next->isEnabled());
    QTRY_VERIFY(!intro.findChild<QLabel*>("errorMessage")->text().isEmpty());
    QVERIFY(space->text().isEmpty());
    intro.setDataDirectory(dir.filePath("new"));
    QTRY_VERIFY(next->isEnabled());
    QCOMPARE(intro.getPruneMiB(), PruneGBtoMiB(3));

    gArgs.ForceSetArg("-prune", "0");
    Intro forced;
    QVERIFY(!forced.findChild<QCheckBox*>("prune")->isEnabled());
    QCOMPARE(forced.getPruneMiB(), int64_t{0});
}

void OptionTests::syncProgress()
{
    PqPreferences preferences;
    QWidget parent;
    parent.resize(1024, 600);
    ModalOverlay overlay(true, &parent);
    parent.show();
    QCoreApplication::processEvents();
    const auto now = QDateTime::currentDateTime();
    overlay.setKnownBestHeight(100, now);
    overlay.tipUpdate(75, now.addSecs(-60), 0.75);
    overlay.showHide();
    QVERIFY(overlay.isLayerVisible());
    QCOMPARE(overlay.findChild<QLabel*>("numberOfBlocksLeft")->text(), QString("25"));
    QCOMPARE(overlay.findChild<QProgressBar*>()->value(), 750);
    auto* eta = overlay.findChild<QLabel*>("expectedTimeLeft");
    QCOMPARE(eta->text(), QString("Unknown"));
    auto* hide = overlay.findChild<QPushButton*>("closeButton");
    QTest::keyClick(hide, Qt::Key_Tab);
    QCOMPARE(parent.focusWidget(), overlay.findChild<QPushButton*>("dismissOverlay"));
    QTest::keyClick(parent.focusWidget(), Qt::Key_Backtab);
    QCOMPARE(parent.focusWidget(), hide);
    QTest::keyClick(hide, Qt::Key_Space);
    QVERIFY(!overlay.isLayerVisible());
    QTest::qWait(1050);
    overlay.tipUpdate(76, now, 0.76);
    overlay.showHide();
    QVERIFY(!overlay.isLayerVisible());
    overlay.toggleVisibility();
    QVERIFY(overlay.isVisible());
    QVERIFY(eta->text() != "Unknown");
    QCOMPARE(overlay.findChild<QLabel*>("percentageProgress")->text(), QString("76.0%"));
    overlay.tipUpdate(74, now, 0.74);
    QCOMPARE(eta->text(), QString("Unknown"));
    QTest::keyClick(&overlay, Qt::Key_Escape);
    QTRY_VERIFY(!overlay.isLayerVisible());
}

void OptionTests::startupPolicy()
{
    PqPreferences preferences;
    QSettings().setValue("pqrequireauth", true);
    SelectParams("reliquiae-pqtest-extra");
    OptionsModel other;
    QVERIFY(!gArgs.IsArgSet("-pqrequireauth"));
    QVERIFY(!other.data(other.index(OptionsModel::RequirePeerAuth), Qt::EditRole).isValid());

    SelectParams(CBaseChainParams::PQTEST);
    gArgs.LockSettings([](util::Settings& settings) {
        settings.command_line_options["pqrequireauth"] = {std::string{"0"}};
        settings.ro_config[""]["pqrequireauth"] = {std::string{"1"}};
    });
    OptionsModel overridden;
    overridden.setNode(m_node);
    QVERIFY(!gArgs.GetBoolArg("-pqrequireauth", true));
    QVERIFY(overridden.peerAuthForced());
    OptionsDialog options(nullptr, false);
    options.setModel(&overridden);
    auto* require = options.findChild<QCheckBox*>("requirePeerAuth");
    QVERIFY(!require->isEnabled() && !require->isChecked());
    QVERIFY(options.findChild<QLabel*>("overriddenByCommandLineLabel")->text().contains("-pqrequireauth=0"));
    QVERIFY(!overridden.setData(overridden.index(OptionsModel::RequirePeerAuth), false));
    QVERIFY(QSettings().value("pqrequireauth").toBool());

    gArgs.ForceSetArg("-pqmember", "2");
    OptionsModel member;
    member.setNode(m_node);
    OptionsDialog forced(nullptr, false);
    forced.setModel(&member);
    require = forced.findChild<QCheckBox*>("requirePeerAuth");
    QVERIFY(!require->isEnabled() && require->isChecked());
    QVERIFY(member.getOverriddenByCommandLine().contains("-pqmember=2"));
}

void OptionTests::settingsDialog()
{
    PqPreferences preferences;
    OptionsModel model;
    model.setNode(m_node);
    QVERIFY(!model.peerAuthForced());
    OptionsDialog cancel(nullptr, true);
    cancel.setModel(&model);
    cancel.findChild<QCheckBox*>("requirePeerAuth")->click();
    cancel.findChild<QPushButton*>("cancelButton")->click();
    QVERIFY(!model.isRestartRequired());
    QVERIFY(!QSettings().value("pqrequireauth").toBool());

    OptionsDialog dialog(nullptr, true, true);
    dialog.setModel(&model);
    auto* tabs = dialog.findChild<QTabWidget*>("tabWidget");
    dialog.setCurrentTab(OptionsDialog::TAB_NETWORK);
    QCOMPARE(tabs->currentWidget()->objectName(), QString("tabNetwork"));
    dialog.findChild<QCheckBox*>("requirePeerAuth")->click();
    QVERIFY(dialog.findChild<QLabel*>("statusLabel")->text().contains("Restart"));
    auto* proxy = dialog.findChild<QCheckBox*>("connectSocks");
    proxy->click();
    auto* address = dialog.findChild<QLineEdit*>("proxyIp");
    address->setText("invalid");
    QVERIFY(!dialog.findChild<QPushButton*>("okButton")->isEnabled());
    address->setText("127.0.0.1");
    proxy->click();
    QVERIFY(dialog.findChild<QPushButton*>("okButton")->isEnabled());
    QVERIFY(dialog.findChild<QLabel*>("statusLabel")->text().contains("Restart"));
    dialog.findChild<QCheckBox*>("coinControlFeatures")->click();
    dialog.setCurrentTab(OptionsDialog::TAB_DISPLAY);
    auto* unit = dialog.findChild<QComboBox*>("unit");
    QCOMPARE(unit->currentText(), QString("tRLQ"));
    unit->setCurrentIndex(1);
    dialog.findChild<QComboBox*>("addressFont")->setCurrentIndex(0);
    dialog.findChild<QComboBox*>("appearance")->setCurrentIndex(2);
    dialog.findChild<QPushButton*>("okButton")->click();
    QCOMPARE(dialog.result(), int(QDialog::Accepted));
    QVERIFY(model.isRestartRequired());
    QVERIFY(!gArgs.GetBoolArg("-pqrequireauth", true));
    QCOMPARE(QSettings().value("appearance").toString(), QString("dark"));
    QCOMPARE(Reliquiae::surface(), QColor("#1c1f2c"));
    QVERIFY(!model.getUseEmbeddedMonospacedFont());
    QCOMPARE(model.getDisplayUnit(), 1);
    gArgs.LockSettings([](util::Settings& settings) { settings.forced_settings.clear(); });
    OptionsModel restarted;
    QVERIFY(gArgs.GetBoolArg("-pqrequireauth", false));
    QVERIFY(restarted.getCoinControlFeatures());
    QVERIFY(!restarted.isRestartRequired());
}

void OptionTests::keyboardNavigation()
{
    PqPreferences preferences;
    Reliquiae::applyAppearance();
    OptionsModel model;
    model.setNode(m_node);
    OptionsDialog options(nullptr, true, true);
    options.setModel(&model);
    auto* bar = options.findChild<QTabWidget*>()->tabBar();
    options.show();
    for (int pixels : {15, 23, 30}) {
        auto font = bar->font();
        font.setPixelSize(pixels);
        bar->setFont(font);
        options.resize(630, 572);
        QCoreApplication::processEvents();
        QVERIFY(bar->font().weight() >= QFont::DemiBold);
        QCOMPARE(bar->font().pixelSize(), pixels);
        QCOMPARE(bar->elideMode(), Qt::ElideNone);
        QVERIFY(bar->usesScrollButtons());
        bar->setFocus();
        bar->setCurrentIndex(0);
        for (int i = 0; i < bar->count(); ++i) {
            if (i) QTest::keyClick(bar, Qt::Key_Right);
            QCOMPARE(bar->currentIndex(), i);
            const auto text = bar->tabText(i);
            const auto size = bar->fontMetrics().size(Qt::TextShowMnemonic, text);
            QVERIFY2(bar->tabRect(i).width() >= size.width() + 32, qPrintable(text));
            QVERIFY(bar->tabRect(i).height() >= size.height());
        }
    }

    options.setCurrentTab(OptionsDialog::TAB_NETWORK);
    auto* incoming = options.findChild<QCheckBox*>("allowIncoming");
    auto* require = options.findChild<QCheckBox*>("requirePeerAuth");
    incoming->setFocus();
    QTest::keyClick(incoming, Qt::Key_Tab);
    QCOMPARE(options.focusWidget(), require);
    QTest::keyClick(require, Qt::Key_Tab);
    QCOMPARE(options.focusWidget(), options.findChild<QCheckBox*>("connectSocks"));
    options.setCurrentTab(OptionsDialog::TAB_DISPLAY);
    auto* unit = options.findChild<QComboBox*>("unit");
    unit->setFocus();
    QTest::keyClick(unit, Qt::Key_Tab);
    QCOMPARE(options.focusWidget(), options.findChild<QComboBox*>("appearance"));
    QTest::keyClick(options.focusWidget(), Qt::Key_Tab);
    QCOMPARE(options.focusWidget(), options.findChild<QComboBox*>("addressFont"));
    QTest::keyClick(options.focusWidget(), Qt::Key_Escape);
    QVERIFY(!options.isVisible());
    QCOMPARE(options.result(), int(QDialog::Rejected));
}
