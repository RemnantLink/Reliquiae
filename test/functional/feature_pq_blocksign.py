#!/usr/bin/env python3
# Distributed under the MIT software license, see the accompanying file COPYING.
"""Public 3-of-4 hybrid certificates on the isolated pqtest chain."""
from copy import deepcopy

from test_framework.messages import CBlock, CBlockHeader, from_hex, ser_string_vector
from test_framework.pq_block import GENESIS, TestFederation, block_digest, combine
from test_framework.test_framework import BitcoinTestFramework
from test_framework.util import assert_equal, assert_raises_rpc_error


class HybridBlockTest(BitcoinTestFramework):
    def set_test_params(self):
        self.chain = 'reliquiae-pqtest'
        self.setup_clean_chain = True
        self.num_nodes = 2

    def setup_network(self):
        # Keep the second node at genesis for multi-page initial sync.
        self.setup_nodes()

    def run_test(self):
        node, peer = self.nodes
        fed = TestFederation(self.config)
        assert_equal(node.getblockhash(0), GENESIS)
        info = node.getblockchaininfo()
        assert_equal(info['current_signblock_hex'], fed.program().hex())
        assert_equal(info['max_block_witness'], 10134)
        assert_equal(info['extension_space'], [])
        block = from_hex(CBlock(), node.getnewblockhex())
        assert_equal(block.m_signblock_witness.stack, [])
        digest = block_digest(block)
        shares = [fed.share(i, digest) for i in range(5)]
        good = combine([shares[2], shares[0], shares[1]])
        assert_equal(len(ser_string_vector(good)), 10134)

        def reject(stack):
            block.m_signblock_witness.stack = stack
            assert_equal(node.submitblock(block.serialize().hex()), 'block-proof-invalid')
            assert_equal(node.getblockcount(), 0)

        reject([])
        reject([good[0]] + good[1::2])  # Schnorr alone
        reject([good[0]] + good[2::2])  # ML-DSA alone
        reject(combine([fed.share(i, bytes(32)) for i in range(3)]))
        reject(good[:5] + good[1:3])  # repeated pair
        reject(good[:5] + list(shares[4][1:]))  # unknown key in a valid slot
        reject([b'\x13'] + good[1:])  # out-of-range bit
        reject([b'\x03'] + good[1:5])  # below threshold
        reject([b'\x0f'] + good[1:])  # too many bits
        reject(good[:2] + [shares[3][2]] + good[3:])  # mixed member
        reject(good[:1] + good[3:5] + good[1:3] + good[5:])  # wrong order
        reject(good[:-1] + [good[-1][:-1]])
        for oversized in (good[:-1] + [good[-1] + b'\x00'], [b'\x07\x00'] + good[1:], good + [b'']):
            block.m_signblock_witness.stack = oversized
            assert_raises_rpc_error(-22, 'Block decode failed', node.submitblock, block.serialize().hex())
        block.m_signblock_witness.stack = []
        assert_raises_rpc_error(-25, 'block-proof-invalid', node.submitheader, CBlockHeader(block).serialize().hex())

        # Change the coinbase witness commitment and update the tx tree.
        # The old certificate must fail before transaction validation.
        changed = deepcopy(block)
        coinbase = changed.vtx[0]
        commit = coinbase.vout[-1].scriptPubKey
        coinbase.vout[-1].scriptPubKey = commit[:-1] + bytes([commit[-1] ^ 1])
        coinbase.rehash()
        changed.hashMerkleRoot = changed.calc_merkle_root()
        changed.m_signblock_witness.stack = good
        assert_equal(node.submitblock(changed.serialize().hex()), 'block-proof-invalid')

        # Changing the policy and collecting fresh valid signatures still fails.
        for change in ('script', 'limit', 'proposal'):
            bad = deepcopy(block)
            entry = bad.m_dynafed_params.m_current
            if change == 'script':
                entry.m_signblockscript = b'\x51'
            elif change == 'limit':
                entry.m_signblock_witness_limit += 1
            else:
                bad.m_dynafed_params.m_proposed = entry
            assert_equal(node.submitblock(fed.sign(bad)), 'block-proof-invalid')

        block.m_signblock_witness.stack = good
        header = CBlockHeader(block).serialize()
        assert_equal(len(header), 10289)
        assert_raises_rpc_error(-22, 'Block header decode failed', node.submitheader, header.hex() + '00')
        assert_raises_rpc_error(-22, 'Block decode failed', node.submitblock, block.serialize().hex() + '00')
        # All failed witnesses share this unsigned ID. None may poison it.
        assert_equal(node.submitheader(header.hex()), None)
        altered = header[:-1] + bytes([header[-1] ^ 1])
        assert_raises_rpc_error(-25, 'block-proof-invalid', node.submitheader, altered.hex())
        assert_equal(node.submitblock(block.serialize().hex()), None)
        assert_equal(node.getblockheader(block.hash, False), header.hex())

        block = from_hex(CBlock(), node.getnewblockhex())
        block.m_dynafed_params.m_current.m_elided_root ^= 1
        assert_equal(node.submitblock(fed.sign(block)), 'block-proof-invalid')
        block.m_dynafed_params.m_current.m_elided_root ^= 1
        assert_equal(node.submitblock(fed.sign(block, (3, 0, 2))), None)
        assert_equal(len(CBlockHeader(block).serialize()), 10283)

        self.log.info('Syncing 131 blocks across the 128-header page boundary')
        tip = fed.generate(node, 129)[-1]
        self.connect_nodes(1, 0)
        self.sync_blocks()
        assert_equal(peer.getbestblockhash(), tip)
        self.restart_node(1, ['-checkblocks=0', '-checklevel=4', '-trim_headers=1'])
        assert_equal(peer.getbestblockhash(), tip)
        assert peer.verifychain(4, 0)
        assert_equal(peer.getblockheader(peer.getblockhash(1), False), header.hex())
        self.restart_node(1, ['-reindex'])
        self.wait_until(lambda: peer.getblockcount() == 131)
        assert_equal(peer.getbestblockhash(), tip)
        assert peer.verifychain(4, 0)
        fed.generate(peer, 1)
        assert_equal(peer.getblockcount(), 132)

        # A longer signed branch wins under Elements' usual chain selection.
        competing = fed.generate(node, 2, b'\x52')[-1]
        self.connect_nodes(1, 0)
        self.sync_blocks()
        assert_equal(peer.getbestblockhash(), competing)
        assert peer.verifychain(4, 0)


if __name__ == '__main__':
    HybridBlockTest().main()
