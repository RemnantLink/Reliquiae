// Copyright (c) 2018 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <chainparams.h>
#include <qt/bitcoin.h>
#include <qt/bitcoinunits.h>
#include <qt/guiutil.h>
#include <qt/federationtab.h>
#include <qt/peertablemodel.h>
#include <qt/networkstyle.h>
#include <qt/reliquiaestyle.h>
#include <qt/test/optiontests.h>
#include <test/util/setup_common.h>
#include <util/system.h>

#include <QScopeGuard>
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
                              CBaseChainParams::REGTEST, CBaseChainParams::LIQUID1, CBaseChainParams::LIQUID1TEST,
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
