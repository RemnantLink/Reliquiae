// Copyright (c) 2018 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <chainparams.h>
#include <qt/bitcoinunits.h>
#include <qt/guiutil.h>
#include <qt/bitcoin.h>
#include <qt/test/optiontests.h>
#include <test/util/setup_common.h>
#include <util/system.h>

#include <QScopeGuard>
#include <QSettings>
#include <QTest>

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
                              CBaseChainParams::REGTEST, CBaseChainParams::LIQUID1, CBaseChainParams::LIQUIDTESTNET,
                              std::string{"reliquiae-pqtest-extra"}, CBaseChainParams::PQTEST}) {
        SelectParams(chain);
        BitcoinUnits model(nullptr);
        const bool pq = chain == CBaseChainParams::PQTEST;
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
