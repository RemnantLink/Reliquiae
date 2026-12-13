#!/usr/bin/env python3
# Distributed under the MIT software license, see the accompanying file COPYING.
"""No-value peg against an external Bitcoin Core regtest binary."""
import os
import subprocess
import sys
from decimal import Decimal
from hashlib import sha256
from pathlib import Path
from time import perf_counter
from unittest.mock import patch

from test_framework import util
from test_framework.messages import CTransaction, from_hex
from test_framework.pq_block import TestFederation
from test_framework.pq_peg import FEE, local_rpc, multisig, pay
from test_framework.segwit_addr import encode_segwit_address
from test_framework.test_framework import BitcoinTestFramework, SkipTest
from test_framework.util import assert_equal, assert_raises_rpc_error, rpc_port


class HybridPegTest(BitcoinTestFramework):
    def set_test_params(self):
        self.chain = 'reliquiae-pqtest'
        self.setup_clean_chain = True
        self.num_nodes = 2
        self.wallet_names = [False, False]

    def setup_network(self):
        # The disconnected peer retains the framework default -validatepegin=0.
        self.setup_nodes()

    def skip_test_if_missing_module(self):
        self.skip_if_no_sqlite()
        if not os.getenv('PQ_BITCOIND'):
            raise SkipTest('Set PQ_BITCOIND to a Bitcoin Core regtest binary')

    def run_test(self):
        directory = Path(self.options.tmpdir) / 'bitcoin'
        directory.mkdir()
        cookie = directory / 'regtest' / '.cookie'
        port = rpc_port(2)
        args = [os.environ['PQ_BITCOIND'], '-regtest', f'-datadir={directory}', f'-rpcport={port}',
                '-listen=0', '-connect=0', '-dnsseed=0', '-fallbackfee=0.00002', '-printtoconsole=0']
        with subprocess.Popen(args) as process:
            try:
                self.wait_until(lambda: cookie.exists() or process.poll() is not None)
                assert_equal(process.poll(), None)
                btc = local_rpc(cookie, port)
                self.restart_node(0, ['-validatepegin=1', '-txindex=1', '-acceptnonstdtxn=0', '-keypool=8',
                                      f'-mainchainrpcport={port}', f'-mainchainrpccookiefile={cookie}'])
                self.round_trip(btc, cookie, port)
            finally:
                if process.poll() is None:
                    process.terminate()
                    process.wait(timeout=30)

    def round_trip(self, btc, cookie, port):
        node = self.nodes[0]
        util.node_fastmerkle = node
        fed = TestFederation(self.config)
        node.createwallet('miner', descriptors=True)
        miner = node.get_wallet_rpc('miner')
        reward = miner.getaddressinfo(miner.getnewaddress())
        fed.generate(node, 1, bytes.fromhex(reward['scriptPubKey']))
        node.createwallet('depositor', descriptors=True)
        node.createwallet('receiver', descriptors=True)
        alice, bob = [node.get_wallet_rpc(name) for name in ('depositor', 'receiver')]
        btc.createwallet('regtest')
        mine = btc.getnewaddress()
        btc.generatetoaddress(101, mine)
        deposit = alice.getpeginaddress()
        assert deposit['claim_script'].startswith('5320')
        assert deposit['mainchain_address'].startswith('bcrt1q')
        funding = btc.sendtoaddress(deposit['mainchain_address'], 2)
        raw = btc.gettransaction(funding)['hex']
        block, = btc.generatetoaddress(1, mine)
        proof = btc.gettxoutproof([funding], block)
        self.log.info('Deposit %d bytes, stripped proof %d bytes', len(raw) // 2, len(proof) // 2)
        early = alice.createrawpegin(raw, proof)
        assert not early['mature']
        immature = alice.signrawtransactionwithwallet(early['hex'])
        assert_raises_rpc_error(-26, 'bad-pegin-witness', node.sendrawtransaction, immature['hex'])
        assert_raises_rpc_error(-8, 'needs more confirmations', alice.claimpegin, raw, proof)
        btc.generatetoaddress(9, mine)

        ready = alice.signrawtransactionwithwallet(immature['hex'])
        assert ready['complete']
        assert_raises_rpc_error(-26, 'bad-pegin-witness', self.nodes[1].sendrawtransaction, ready['hex'])
        for index, reason in [(2, 'invalid Schnorr'), (3, 'invalid ML-DSA-65')]:
            broken = from_hex(CTransaction(), ready['hex'])
            stack = broken.wit.vtxinwit[0].scriptWitness.stack
            stack[index] = bytes([stack[index][0] ^ 1]) + stack[index][1:]
            assert_raises_rpc_error(-26, reason, node.sendrawtransaction, broken.serialize().hex())
        for index in (3, 5):
            broken = from_hex(CTransaction(), ready['hex'])
            stack = broken.wit.vtxinwit[0].peginWitness.stack
            stack[index] = bytes.fromhex('0014' + '11' * 20) if index == 3 else stack[index][:-1]
            assert_raises_rpc_error(-26, 'pegin-no-witness', node.sendrawtransaction, broken.serialize().hex())

        # A correctly signed transaction with a classical first output is invalid.
        bad = from_hex(CTransaction(), alice.createrawpegin(raw, proof)['hex'])
        bad.vout[0].scriptPubKey = bytes.fromhex('0014' + '11' * 20)
        signed = alice.signrawtransactionwithwallet(bad.serialize().hex())
        assert signed['complete']
        assert_raises_rpc_error(-26, 'bad-hybrid-peg', node.sendrawtransaction, signed['hex'])

        def confirm(label, elapsed, txid):
            tx = node.getrawtransaction(txid, True)
            vin, = tx['vin']
            assert_equal([len(bytes.fromhex(x)) for x in vin['txinwitness']], [32, 1952, 64, 3309])
            fee, = [v['value'] for v in tx['vout'] if v['scriptPubKey']['type'] == 'fee']
            self.log.info('%s RPC %.2f ms, %d bytes, %d WU, %d vB, fee %s',
                          label, 1000 * elapsed, tx['size'], tx['weight'], tx['vsize'], fee)
            fed.generate(node, 1)
            assert_equal(node.getrawmempool(), [])
            return tx, fee

        # The GUI reviews a specific wallet output and fee before signing.
        reviewed = node.decoderawtransaction(early['hex'])
        address = reviewed['vout'][0]['scriptPubKey']['address']
        fee = reviewed['vout'][1]['value']
        params = (raw, proof, deposit['claim_script'])
        assert_raises_rpc_error(-5, 'this wallet', alice.claimpegin, *params, bob.getnewaddress(), fee)
        assert_raises_rpc_error(-4, 'fee changed', alice.claimpegin, *params, address, fee + Decimal('0.00000001'))
        assert_equal(node.getrawmempool(), [])
        start = perf_counter()
        claim_id = alice.claimpegin(*params, address, fee)
        claim, fee1 = confirm('claim', perf_counter() - start, claim_id)
        assert_equal(claim['vout'][0]['scriptPubKey']['address'], address)
        assert_equal(fee1, fee)
        assert_equal(fee1 * 100000000, 20 * claim['vsize'])
        assert claim['vin'][0]['is_pegin']
        assert claim['vout'][0]['scriptPubKey']['hex'].startswith('5320')
        assert_equal(alice.getbalance()['bitcoin'], 2 - fee1)
        assert_raises_rpc_error(-4, 'pegin-already-claimed', alice.claimpegin, raw, proof)
        address = bob.getnewaddress()
        start = perf_counter()
        payment_id = alice.sendtoaddress(address, 1)
        payment, fee2 = confirm('payment', perf_counter() - start, payment_id)
        assert_equal(payment['vin'][0]['txid'], claim['txid'])
        assert_equal(bob.getbalance()['bitcoin'], 1)
        destination = btc.getnewaddress('', 'bech32')
        assert_raises_rpc_error(-4, 'fee changed', bob.sendtomainchain, destination, Decimal('0.5'),
                                False, False, Decimal('0.00000001'))
        assert_equal(node.getrawmempool(), [])
        start = perf_counter()
        request = bob.sendtomainchain(destination, Decimal('0.5'), False, False, Decimal('0.00032380'))
        elapsed = perf_counter() - start
        # The template contains the request but lacks a quorum.
        assert_equal(node.submitblock(node.getnewblockhex()), 'block-proof-invalid')
        self.refusal('not certified', node, btc, request)
        assert_equal(btc.getrawmempool(), [])
        burn, fee3 = confirm('burn', elapsed, request)
        assert_equal(burn['vin'][0]['txid'], payment['txid'])
        assert_equal(bob.getbalance()['bitcoin'], Decimal('0.5') - fee3)
        assert_equal(alice.getbalance()['bitcoin'], 1 - fee1 - fee2)

        # Refuse incomplete certificate data even from a node reporting confirmations.
        incomplete = node.getblock(node.getbestblockhash(), 2)
        incomplete['signblock_witness_hex'] = []
        with patch.object(node, 'getblock', return_value=incomplete):
            self.refusal('missing hybrid certificate', node, btc, request)

        start = perf_counter()
        payout = subprocess.check_output([
            sys.executable, '-m', 'test_framework.pq_peg', request,
            '--side-cookie', str(Path(node.datadir) / self.chain / '.cookie'), '--side-port', str(rpc_port(0)),
            '--bitcoin-cookie', str(cookie), '--bitcoin-port', str(port),
        ], cwd=Path(__file__).parent, text=True).strip()
        elapsed = perf_counter() - start
        tx = btc.getrawtransaction(payout, True)
        self.log.info('Payout %.2f ms, %d bytes, %d WU, %d vB', 1000 * elapsed, tx['size'], tx['weight'], tx['vsize'])
        vin, = tx['vin']
        assert_equal(vin['txid'], funding)
        assert_equal(len(vin['txinwitness']), 5)
        assert_equal(tx['vout'][0]['scriptPubKey']['address'], destination)
        self.refusal('deposit spent', node, btc, request)
        btc.generatetoaddress(1, mine)
        assert_equal(btc.getreceivedbyaddress(destination), Decimal('0.5') - FEE)
        reserve = btc.gettxout(payout, 1)
        assert_equal(reserve['value'], Decimal('1.5'))
        assert_equal(reserve['scriptPubKey']['hex'], node.getsidechaininfo()['current_fedpeg_programs'][0])
        assert_equal(reserve['value'], alice.getbalance()['bitcoin'] + bob.getbalance()['bitcoin'] + fee1 + fee2 + fee3)
        assert node.verifychain(4, 0)

        # Even a certified burn of a matured C1 reward has no backing.
        fed.generate(node, 100)
        synthetic = miner.sendtomainchain(btc.getnewaddress('', 'bech32m'), Decimal('0.5'))
        fed.generate(node, 1)
        self.refusal('coinbase', node, btc, synthetic)
        # Even a real, correctly tweaked parent output for a v0 claim is unusable.
        classical = bytes.fromhex('0014' + '11' * 20)
        contract, _ = multisig(classical)
        bad_funding = btc.sendtoaddress(encode_segwit_address('bcrt', 0, sha256(contract).digest()), Decimal('0.01'))
        bad_block, = btc.generatetoaddress(1, mine)
        assert_raises_rpc_error(-8, 'Expected a pqh claim script', alice.claimpegin,
                                btc.gettransaction(bad_funding)['hex'], btc.gettxoutproof([bad_funding], bad_block),
                                classical.hex())
        assert_equal(btc.getrawmempool(), [])

        # Coinbase deposits have a different depth threshold. The two
        # additional wallet blocks still apply after consensus maturity.
        coinbase = alice.getpeginaddress()
        block, = btc.generatetoaddress(1, coinbase['mainchain_address'])
        txid = btc.getblock(block)['tx'][0]
        params = (btc.getrawtransaction(txid, False, block), btc.gettxoutproof([txid], block), coinbase['claim_script'])
        btc.generatetoaddress(99, mine)
        assert not alice.createrawpegin(*params)['mature']
        btc.generatetoaddress(2, mine)
        assert alice.createrawpegin(*params)['mature']

    @staticmethod
    def refusal(reason, node, btc, request):
        try:
            with patch.object(btc, 'signrawtransactionwithkey', side_effect=AssertionError('premature signing')):
                pay(node, btc, request)
        except ValueError as exc:
            assert reason in str(exc), exc
        else:
            raise AssertionError('unexpected payout')


if __name__ == '__main__':
    HybridPegTest().main()
