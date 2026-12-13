#!/usr/bin/env python3
# Distributed under the MIT software license, see the accompanying file COPYING.
"""SQLite pqh wallet receive, change, ALL spends and offline backup recovery."""
from decimal import Decimal
from pathlib import Path

from test_framework import util
from test_framework.pq_block import TestFederation
from test_framework.test_framework import BitcoinTestFramework
from test_framework.util import assert_equal, assert_raises_rpc_error


class HybridWalletTest(BitcoinTestFramework):
    def set_test_params(self):
        self.chain = 'reliquiae-pqtest'
        self.setup_clean_chain = True
        self.num_nodes = 1
        self.wallet_names = [False]
        self.extra_args = [['-keypool=6', '-acceptnonstdtxn=0']]

    def skip_test_if_missing_module(self):
        self.skip_if_no_sqlite()

    def run_test(self):
        node = self.nodes[0]
        util.node_fastmerkle = node
        fed = TestFederation(self.config)
        node.createwallet('alice', descriptors=True)
        node.createwallet('bob', descriptors=True, passphrase='test-only')
        alice, bob = [node.get_wallet_rpc(name) for name in ('alice', 'bob')]
        assert_equal(alice.getwalletinfo()['format'], 'sqlite')
        descs = alice.listdescriptors()['descriptors']
        assert_equal(len(descs), 2)
        assert all(d['desc'].startswith('pqh(') and d['active'] for d in descs)
        first = alice.getnewaddress()
        info = alice.getaddressinfo(first)
        assert first.startswith('rpq1r') and info['ismine'] and info['solvable']
        assert_equal(info['witness_version'], 3)
        fed.generate(node, 1, bytes.fromhex(info['scriptPubKey']))
        fed.generate(node, 100)
        assert_equal(alice.getbalance()['bitcoin'], 50)
        utxo, = alice.listunspent()
        assert_equal(utxo['address'], first)
        assert utxo['spendable'] and utxo['solvable']

        backup = str(Path(self.options.tmpdir) / 'alice.sqlite')
        alice.backupwallet(backup)

        def confirm(txid, inputs=1):
            tx = node.getrawtransaction(txid, True)
            assert_equal(len(tx['vin']), inputs)
            for vin in tx['vin']:
                assert_equal([len(bytes.fromhex(x)) for x in vin['txinwitness']], [32, 1952, 64, 3309])
            fee, = [v['value'] for v in tx['vout'] if v['scriptPubKey']['type'] == 'fee']
            assert_equal(fee * 100000000, 2 * tx['vsize'])
            self.log.info('Hybrid payment weight %d vsize %d fee %s', tx['weight'], tx['vsize'], fee)
            fed.generate(node, 1)
            assert_equal(node.getrawmempool(), [])
            return fee

        fee1 = confirm(alice.sendtoaddress(address=bob.getnewaddress(), amount=7, fee_rate=2))
        fee2 = confirm(alice.sendmany(dummy='', amounts={bob.getnewaddress(): 2, bob.getnewaddress(): 3}, fee_rate=2))
        assert_equal(bob.getbalance()['bitcoin'], 12)
        node.unloadwallet('bob')
        node.loadwallet('bob')
        bob = node.get_wallet_rpc('bob')
        assert_equal(bob.getbalance()['bitcoin'], 12)
        receipt = alice.getnewaddress()
        assert_raises_rpc_error(-13, 'walletpassphrase', bob.sendtoaddress, receipt, 11)
        bob.walletpassphrase('test-only', 60)
        # Force all three of Bob's outputs, independent of coin selection order.
        confirm(bob.sendtoaddress(address=receipt, amount=11, fee_rate=2), inputs=3)
        balance = Decimal(49) - fee1 - fee2
        assert_equal(alice.getbalance()['bitcoin'], balance)
        coins = {u['address'] for u in alice.listunspent()}
        assert len(coins) == 2 and receipt in coins
        next_receive = alice.getnewaddress()
        next_change = alice.getrawchangeaddress()
        node.unloadwallet('alice')
        node.restorewallet('restored', backup)
        restored = node.get_wallet_rpc('restored')
        assert restored.getaddressinfo(first)['ismine']
        assert_equal({u['address'] for u in restored.listunspent()}, coins)
        assert_equal(restored.getbalance()['bitcoin'], balance)
        assert_equal(restored.getnewaddress(), next_receive)
        assert_equal(restored.getrawchangeaddress(), next_change)
        # In-place encryption rotates the active descriptors. The previous
        # receive and change seeds must still unlock and sign after reload.
        restored.encryptwallet('rotated-test')
        node.unloadwallet('restored')
        node.loadwallet('restored')
        restored = node.get_wallet_rpc('restored')
        assert_equal(restored.getwalletinfo()['unlocked_until'], 0)
        new_receive = restored.getnewaddress()  # cached while locked
        encrypted_backup = str(Path(self.options.tmpdir) / 'encrypted.sqlite')
        restored.backupwallet(encrypted_backup)
        node.unloadwallet('restored')
        node.restorewallet('encrypted-copy', encrypted_backup)
        restored = node.get_wallet_rpc('encrypted-copy')
        assert_equal(restored.getwalletinfo()['unlocked_until'], 0)
        assert restored.getaddressinfo(new_receive)['ismine']
        assert restored.getaddressinfo(first)['ismine']
        assert_raises_rpc_error(-14, 'incorrect', restored.walletpassphrase, 'incorrect', 60)
        restored.walletpassphrase('rotated-test', 60)
        fee3 = confirm(restored.sendtoaddress(address=bob.getnewaddress(), amount=40, fee_rate=2), inputs=2)
        assert_equal(restored.getbalance()['bitcoin'], balance - 40 - fee3)


if __name__ == '__main__':
    HybridWalletTest().main()
