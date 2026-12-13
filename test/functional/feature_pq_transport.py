#!/usr/bin/env python3
# Distributed under the MIT software license, see the accompanying file COPYING.
"""Mandatory hybrid transport on a three-node line, including both relay hops."""
import socket

from feature_pq_spend import HybridSpendTest
from test_framework.messages import hash256, msg_version
from test_framework.util import assert_equal, p2p_port


class HybridTransportTest(HybridSpendTest):
    def add_options(self, parser):
        parser.add_argument('--lookalike', action='store_true', help='Check a custom chain with a similar name')

    def set_test_params(self):
        super().set_test_params()
        if self.options.lookalike:
            self.chain = 'reliquiae-pqtest-other'
            return
        self.num_nodes = 3
        self.extra_args.append(['-acceptnonstdtxn=0'])

    def check_line(self):
        for node, count in zip(self.nodes, (1, 2, 1)):
            peers = node.getpeerinfo()
            assert_equal(len(peers), count)
            for peer in peers:
                assert_equal(peer['transport_protocol_type'], 'xwing-v1')
                assert_equal(peer['pq'], True)
                assert peer['version'] > 0

    def refuse_legacy(self):
        node = self.nodes[0]
        version = msg_version()
        version.nVersion = 70016
        payload = version.serialize()
        v1 = (bytes.fromhex('d3c265a9') + b'version'.ljust(12, b'\0') +
              len(payload).to_bytes(4, 'little') + hash256(payload)[:4] + payload)
        # A BIP324 initiator starts with a 64-byte ElligatorSwift encoding.
        # Every 64-byte string decodes. There is no suite negotiation in v2.
        for first in (v1, bytes(range(64)), b'RPQT\x01\x00'):
            with node.assert_debug_log(['v1 and classical v2 disabled']):
                with socket.create_connection(('127.0.0.1', p2p_port(0)), timeout=3) as sock:
                    self.wait_until(lambda: len(node.getpeerinfo()) == 2)
                    pending, = [p for p in node.getpeerinfo() if not p['pq']]
                    assert_equal(pending['transport_protocol_type'], 'detecting')
                    assert_equal(pending['version'], 0)
                    sock.sendall(first)
                    assert_equal(sock.recv(1), b'')
            self.wait_until(lambda: len(node.getpeerinfo()) == 1)

        # On outbound connections only the fixed hello may precede confirmation.
        # A classical reply must close the socket without a plaintext retry.
        with socket.socket() as listener:
            listener.bind(('127.0.0.1', 0))
            listener.listen()
            listener.settimeout(5)
            node.addnode('127.0.0.1:{}'.format(listener.getsockname()[1]), 'onetry')
            sock, _ = listener.accept()
            with sock, node.assert_debug_log(['v1 and classical v2 disabled']):
                sock.settimeout(3)
                hello = sock.recv(1275, socket.MSG_WAITALL)
                assert_equal(len(hello), 1275)
                assert_equal(hello[:10], b'RPQT\x01\x01' + bytes.fromhex('d3c265a9'))
                sock.sendall(bytes(range(64)))
                assert_equal(sock.recv(1), b'')
        self.wait_until(lambda: len(node.getpeerinfo()) == 1)

        # A stalled connection must expire even with the framework's long peertimeout.
        with node.assert_debug_log(['pqtest hybrid handshake timeout']):
            with socket.create_connection(('127.0.0.1', p2p_port(0)), timeout=10) as sock:
                sock.sendall(b'RPQT')
                assert_equal(sock.recv(1), b'')
        self.wait_until(lambda: len(node.getpeerinfo()) == 1)

    def run_test(self):
        if self.options.lookalike:
            for node in self.nodes:
                assert_equal(node.getblockchaininfo()['chain'], self.chain)
                peer, = node.getpeerinfo()
                assert_equal(peer['transport_protocol_type'], 'v1')
                assert_equal(peer['pq'], False)
                assert peer['version'] > 0
            return
        self.check_line()
        self.refuse_legacy()
        self.disconnect_nodes(2, 1)
        self.connect_nodes(2, 1)
        self.check_line()
        # Run the same signed blocks, mempool sync and multi-record 512-input
        # block as the two-node case. Only the first node creates the spends.
        super().run_test()
        self.check_line()
        assert_equal(self.nodes[2].getbestblockhash(), self.nodes[0].getbestblockhash())


if __name__ == '__main__':
    HybridTransportTest().main()
