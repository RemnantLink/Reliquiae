#!/usr/bin/env python3
# Distributed under the MIT software license, see the accompanying file COPYING.
"""No-value native v3 spends. Both signing keys are PUBLIC test fixtures."""
import os
import struct
import subprocess
from hashlib import sha256

from test_framework import util
from test_framework.blocktools import get_witness_script
from test_framework.key import TaggedHash, compute_xonly_pubkey, sign_schnorr
from test_framework.messages import (
    CBlock, COutPoint, CTransaction, CTxIn, CTxInWitness, CTxOut, CTxOutWitness,
    from_hex, ser_string, ser_string_vector,
)
from test_framework.pq_block import GENESIS, TestFederation
from test_framework.segwit_addr import encode_segwit_address
from test_framework.test_framework import BitcoinTestFramework
from test_framework.util import assert_equal

SECRET = (7).to_bytes(32, 'big')
XONLY = compute_xonly_pubkey(SECRET)[0]


def body(tx, spent):
    """Independent wire-format implementation of the cached ALL body."""
    assert_equal(len(spent), len(tx.vin))
    flags = bytes((0x40 if i.m_is_pegin else 0) | (0 if i.assetIssuance.isNull() else 0x80) for i in tx.vin)
    aux = b''.join(w.serialize_issuance_proofs() + ser_string_vector(w.peginWitness.stack) for w in tx.wit.vtxinwit)
    aux += b''.join(w.serialize() for w in tx.wit.vtxoutwit)
    parts = [
        flags,
        b''.join(i.prevout.serialize() for i in tx.vin),
        b''.join(struct.pack('<I', i.nSequence) for i in tx.vin),
        b''.join(ser_string(o.scriptPubKey) for o in spent),
        b''.join(o.nAsset.serialize() + o.nValue.serialize() for o in spent),
        b''.join(i.assetIssuance.taphash_asset_issuance_serialize() for i in tx.vin),
        b''.join(o.serialize() for o in tx.vout),
        aux,
    ]
    return sha256(struct.pack('<iI', tx.nVersion, tx.nLockTime) + b''.join(sha256(p).digest() for p in parts)).digest()


def recommit(block):
    """Rebuild the witness commitment so failure reaches ConnectBlock."""
    coinbase = block.vtx[0]
    nonce = int.from_bytes(coinbase.wit.vtxinwit[0].scriptWitness.stack[0], 'little')
    coinbase.vout[-1].scriptPubKey = get_witness_script(int(block.calc_witness_merkle_root(), 16), nonce)
    coinbase.rehash()
    block.hashMerkleRoot = block.calc_merkle_root()
    block.rehash()


class HybridSpendTest(BitcoinTestFramework):
    def set_test_params(self):
        self.chain = 'reliquiae-pqtest'
        self.setup_clean_chain = True
        self.num_nodes = 2
        self.extra_args = [['-acceptnonstdtxn=0', '-par=1'], ['-acceptnonstdtxn=0', '-par=4']]

    def ml(self, messages):
        env = self.config['environment']
        helper = os.path.join(env['BUILDDIR'], 'src', 'test', 'pq_sign' + env['EXEEXT'])
        result = subprocess.check_output([helper], input=b''.join(messages))
        assert_equal(len(result), 1952 + 3309 * len(messages))
        return result

    def sign(self, tx, spent, genesis):
        tx.wit.vtxinwit = [CTxInWitness() for _ in tx.vin]
        tx.wit.vtxoutwit = [CTxOutWitness() for _ in tx.vout]
        prefix = genesis + struct.pack('<IBB', 1, 1, 1) + body(tx, spent)
        digests = [TaggedHash('Reliquiae/PQTest/Spend/v1', prefix + struct.pack('<I', i)) for i in range(len(spent))]
        signed = self.ml(digests)
        for i, digest in enumerate(digests):
            start = 1952 + 3309 * i
            tx.wit.vtxinwit[i].scriptWitness.stack = [
                XONLY, signed[:1952], sign_schnorr(SECRET, digest), signed[start:start + 3309],
            ]
        tx.rehash()

    def run_test(self):
        node = self.nodes[0]
        util.node_fastmerkle = node
        assert_equal(node.getblockchaininfo()['chain'], self.chain)
        genesis = bytes.fromhex(node.getblockhash(0))[::-1]
        assert_equal(genesis[::-1].hex(), GENESIS)
        mlpk = self.ml([])
        commitment = TaggedHash('Reliquiae/PQTest/Key/v1', genesis + bytes([1, 1]) + XONLY + mlpk)
        address = encode_segwit_address('rpq', 3, commitment)
        script = b'\x53\x20' + commitment
        assert_equal(node.validateaddress(address)['scriptPubKey'], script.hex())
        self.federation = TestFederation(self.config)
        first = self.federation.generate(node, 101, script)[0]
        self.sync_all()
        coinbase = from_hex(CBlock(), node.getblock(first, 0)).vtx[0]
        coinbase.rehash()
        prev = coinbase.vout[0]
        assert_equal(prev.scriptPubKey, script)
        tx = CTransaction()
        tx.vin = [CTxIn(COutPoint(coinbase.sha256, 0))]
        tx.vout = [CTxOut(4999990000, script, prev.nAsset), CTxOut(10000, b'', prev.nAsset)]
        self.sign(tx, [prev], genesis)
        good = tx.wit.vtxinwit[0].scriptWitness.stack
        self.log.info('Single input weight %d, vsize %d', tx.get_weight(), tx.get_vsize())
        assert_equal(len(ser_string_vector(good)), 5366)

        def reject(stack, reason, script_sig=b''):
            bad = CTransaction(tx)
            bad.vin[0].scriptSig = script_sig
            bad.wit.vtxinwit[0].scriptWitness.stack = stack
            result = node.testmempoolaccept([bad.serialize().hex()])[0]
            assert_equal(result['allowed'], False)
            assert reason in result['reject-reason'], result
            return bad

        for i in range(4):
            reject(good[:i] + good[i+1:], 'expected four witness items')
            for item in [good[i][:-1], good[i] + b'\x00']:
                reject(good[:i] + [item] + good[i+1:], 'wrong witness item size')
        reject([], 'expected four witness items')
        reject(good, 'Witness requires empty scriptSig', b'\x51')
        reject(good + [b''], 'expected four witness items')
        reject([mlpk, XONLY] + good[2:], 'wrong witness item size')
        for i, reason in enumerate(['key commitment mismatch'] * 2 + ['invalid Schnorr', 'invalid ML-DSA-65']):
            changed = bytes([good[i][0] ^ 1]) + good[i][1:]
            invalid = reject(good[:i] + [changed] + good[i+1:], reason)
        other = CTransaction(tx)
        self.sign(other, [prev], bytes(32))
        reject(other.wit.vtxinwit[0].scriptWitness.stack, 'invalid Schnorr')

        block = from_hex(CBlock(), node.getnewblockhex())
        block.vtx.append(invalid)
        recommit(block)
        invalid_hex = self.federation.sign(block)
        reason = node.submitblock(invalid_hex)
        assert reason and 'invalid ML-DSA-65' in reason, reason
        # Use a distinct header in case compact relay already delivered the
        # first one. Parallel validation reports a generic queue failure.
        block.nTime += 1
        assert_equal(self.nodes[1].submitblock(self.federation.sign(block)), 'block-validation-failed')
        assert_equal(node.getblockcount(), 101)
        assert_equal(node.sendrawtransaction(tx.serialize().hex()), tx.hash)
        self.sync_mempools()
        for peer in self.nodes[1:]:
            assert_equal(peer.getrawmempool(), [tx.hash])
        for connected in self.nodes:
            peers = connected.getpeerinfo()
            assert peers and all(p['pq'] and p['transport_protocol_type'] == 'xwing-v1' for p in peers)
        # Only the witness changes. The txid still matches but the old
        # witness commitment must fail even with a cached valid spend.
        stale = from_hex(CBlock(), node.getnewblockhex())
        assert_equal(len(stale.vtx), 2)
        stale.vtx[1] = invalid
        assert_equal(node.submitblock(self.federation.sign(stale)), 'bad-witness-merkle-match')
        self.federation.generate(node, 1, script)
        self.sync_all()
        assert node.gettxout(tx.hash, 0)
        self.check_budget(node, script, genesis, tx)

    def check_budget(self, node, script, genesis, funding):
        # Nine independent transactions. The lower-fee final input would put
        # the template two checks over budget, while still below 4 MWU.
        self.log.info('Testing 512 and 513 hybrid inputs')
        prev = funding.vout[0]
        split = CTransaction()
        split.vin = [CTxIn(COutPoint(funding.sha256, 0))]
        amount, remainder = divmod(4999990000 - 50000, 513)
        split.vout = [CTxOut(amount, prev.scriptPubKey, prev.nAsset) for _ in range(513)]
        split.vout.append(CTxOut(50000 + remainder, b'', prev.nAsset))
        self.sign(split, [prev], genesis)
        node.sendrawtransaction(split.serialize().hex())
        self.federation.generate(node, 1, script)
        self.sync_all()
        for start in range(0, 513, 64):
            tx = CTransaction()
            tx.vin = [CTxIn(COutPoint(split.sha256, j)) for j in range(start, min(start + 64, 513))]
            count = len(tx.vin)
            fee = 2000 * count
            tx.vout = [CTxOut(amount * count - fee, prev.scriptPubKey, prev.nAsset), CTxOut(fee, b'', prev.nAsset)]
            self.sign(tx, split.vout[start:start + count], genesis)
            node.sendrawtransaction(tx.serialize().hex())
        assert_equal(len(node.getrawmempool()), 9)
        block = from_hex(CBlock(), node.getnewblockhex())
        assert_equal(sum(len(t.vin) for t in block.vtx[1:]), 512)
        block.vtx.append(tx)
        recommit(block)
        assert_equal(node.submitblock(self.federation.sign(block)), 'bad-blk-hybrid-checks')
        self.federation.generate(node, 1, script)
        self.sync_blocks()
        assert_equal(node.getrawmempool(), [tx.hash])
        self.federation.generate(node, 1, script)
        self.sync_all()
        assert_equal(node.getrawmempool(), [])


if __name__ == '__main__':
    HybridSpendTest().main()
