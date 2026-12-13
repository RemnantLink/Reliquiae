#!/usr/bin/env python3
# Distributed under the MIT software license, see the accompanying file COPYING.
"""Trust policy applies before version exchange, including manual connections."""
import os
from pathlib import Path

from test_framework.test_framework import BitcoinTestFramework
from test_framework.util import assert_equal, p2p_port


class PeerAuthenticationTest(BitcoinTestFramework):
    def set_test_params(self):
        self.chain = 'reliquiae-pqtest'
        self.setup_clean_chain = True
        self.num_nodes = 2

    def refuse(self, enforcing):
        with self.nodes[enforcing].assert_debug_log(['pqtest hybrid handshake refused']):
            self.nodes[0].addnode(f'127.0.0.1:{p2p_port(1)}', 'onetry')
        self.wait_until(lambda: not any(node.getpeerinfo() for node in self.nodes))

    def check_pair(self, trust):
        for i, node in enumerate(self.nodes):
            peer, = node.getpeerinfo()
            assert_equal(peer['pq_auth'], trust)
            assert_equal(peer['pq_identity'], self.nodes[1-i].getnetworkinfo()['pq_identity'])
            assert peer['pq'] and peer['version'] > 0

    def run_test(self):
        a, b = [node.getnetworkinfo()['pq_identity'] for node in self.nodes]
        assert a != b and len(a) == len(b) == 64
        self.check_pair('none')
        key = Path(self.nodes[0].datadir) / self.chain / 'pqidentity.key'
        if os.name == 'posix':
            assert_equal(key.stat().st_mode & 0o777, 0o600)
        self.restart_node(0, ['-pqpeer=' + a])
        assert_equal(self.nodes[0].getnetworkinfo()['pq_identity'], a)
        self.refuse(0)
        self.restart_node(0, ['-pqpeer=' + b])
        self.restart_node(1, ['-pqrequireauth'])
        self.refuse(1)
        self.restart_node(1, ['-pqrequireauth', '-pqpeer=' + a])
        self.connect_nodes(0, 1)
        self.check_pair('verified')
        self.restart_node(0, ['-pqidentity=0'])
        self.refuse(1)
        self.restart_node(1, [])
        self.connect_nodes(0, 1)
        peer, = self.nodes[1].getpeerinfo()
        assert_equal(peer['pq_identity'], '')
        assert_equal(peer['pq_auth'], 'none')
        assert peer['pq'] and peer['version'] > 0
        self.restart_node(0, ['-pqmember=0'])
        self.restart_node(1, [])
        self.refuse(0)
        # A member accepts an operator-pinned relay as well as the roster.
        self.restart_node(0, ['-pqmember=0', '-pqrequireauth', '-pqpeer=' + b])
        self.connect_nodes(0, 1)
        self.check_pair('verified')
        self.restart_node(0, ['-pqmember=0', '-pqrequireauth', '-pqpeer=' + a])
        self.restart_node(1, [])
        self.refuse(0)
        self.restart_node(0, ['-pqmember=0'])
        self.restart_node(1, ['-pqmember=1'])
        self.connect_nodes(0, 1)
        self.check_pair('verified')
        self.stop_node(0)
        self.nodes[0].assert_start_raises_init_error(['-pqpeer=bad'], 'Error: Invalid -pqpeer commitment')
        if os.name == 'posix':
            key.chmod(0o644)
            self.nodes[0].assert_start_raises_init_error([], 'Error: Cannot create or read private pqidentity.key (expected owner-only permissions)')
            key.chmod(0o600)
        self.start_node(0, [])
        assert_equal(self.nodes[0].getnetworkinfo()['pq_identity'], a)


if __name__ == '__main__':
    PeerAuthenticationTest().main()
