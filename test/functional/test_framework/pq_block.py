# Distributed under the MIT software license, see the accompanying file COPYING.
"""Public no-value pqtest block keys. No node-side signing or key import."""
import os
import subprocess
from hashlib import sha256

from test_framework.key import TaggedHash, compute_xonly_pubkey, sign_schnorr
from test_framework.messages import CBlock, from_hex, ser_string, ser_uint256
from test_framework.util import assert_equal

GENESIS = '7ee023d456a90c0e3ac10cfca7add07f271a0be224ae54c1712a71fd2b52d898'


def block_digest(block):
    # rehash() uses the unsigned dynafed header, excluding all signatures.
    return TaggedHash('Reliquiae/PQTest/Block/v1', bytes.fromhex(GENESIS)[::-1] +
                      ser_string(b'reliquiae-pqtest') + bytes(4) + ser_uint256(block.rehash()))


def combine(shares):
    """Combine exactly three distinct (index, Schnorr, ML-DSA) shares."""
    if len(shares) != 3 or len({i for i, _, _ in shares}) != 3:
        raise ValueError('expected three different signers')
    bitmap = 0
    pairs = []
    for i, schnorr, ml in sorted(shares):
        if not 0 <= i < 4 or len(schnorr) != 64 or len(ml) != 3309:
            raise ValueError('invalid signer or signature length')
        bitmap |= 1 << i
        pairs.extend([schnorr, ml])
    return [bytes([bitmap])] + pairs


class TestFederation:
    def __init__(self, config):
        env = config['environment']
        self.helper = os.path.join(env['BUILDDIR'], 'src', 'test', 'pq_sign' + env['EXEEXT'])

    def keys_and_signature(self, i, digest=b''):
        secret = (20 + i).to_bytes(32, 'big')
        result = subprocess.check_output([self.helper, str(i)], input=digest)
        assert_equal(len(result), 1952 + (3309 if digest else 0))
        return secret, result[:1952], result[1952:]

    def program(self):
        keys = b''
        for i in range(4):
            secret, pk, _ = self.keys_and_signature(i)
            keys += compute_xonly_pubkey(secret)[0] + pk
        root = TaggedHash('Reliquiae/PQTest/Roster/v1', bytes([1, 3, 4]) + keys)
        return b'\x00\x20' + sha256(b'\x6a\x20' + root).digest()

    def share(self, i, digest):
        secret, _, ml = self.keys_and_signature(i, digest)
        return i, sign_schnorr(secret, digest), ml

    def sign(self, block, members=(0, 1, 2)):
        digest = block_digest(block)
        block.m_signblock_witness.stack = combine([self.share(i, digest) for i in members])
        return block.serialize().hex()

    def generate(self, node, count, script=None):
        hashes = []
        for _ in range(count):
            block = from_hex(CBlock(), node.getnewblockhex())
            if script is not None:
                block.vtx[0].vout[0].scriptPubKey = script
                block.vtx[0].rehash()
                block.hashMerkleRoot = block.calc_merkle_root()
            assert_equal(node.submitblock(self.sign(block)), None)
            hashes.append(block.hash)
        return hashes
