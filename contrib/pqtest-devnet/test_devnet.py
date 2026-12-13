#!/usr/bin/env python3
# Distributed under the MIT software license, see the accompanying file COPYING.
"""Bring the devnet up over P2P, wait for five blocks, pay, and confirm it stops.

The wallet must see member0's height through relay, and the demo payment must
be certified in a block without an RPC copy onto member0 or the wallet.
"""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import time
from decimal import Decimal


ROOT = Path(__file__).resolve().parents[2]
DEVNET = Path(__file__).resolve().parent / 'devnet.py'
BIN = ROOT / '.tmp' / 'build' / 'src'


def run(datadir, *args, check=True, timeout=600, quiet=False):
    command = [sys.executable, str(DEVNET), *args, '--datadir-root', str(datadir), '--bin-dir', str(BIN)]
    result = subprocess.run(command, text=True, capture_output=True, timeout=timeout)
    if not quiet:
        sys.stdout.write(result.stdout)
        sys.stderr.write(result.stderr)
    if check and result.returncode:
        if quiet:
            sys.stdout.write(result.stdout)
            sys.stderr.write(result.stderr)
        raise SystemExit('devnet ' + args[0] + ' exited ' + str(result.returncode))
    return result


def processes_using(datadir):
    listed = subprocess.run(['ps', 'ax', '-o', 'pid=,command='], text=True, capture_output=True, check=True)
    hits = []
    for line in listed.stdout.splitlines():
        if str(datadir) in line:
            hits.append(line.strip())
    return hits


def status(datadir):
    result = run(datadir, 'status', quiet=True)
    return json.loads(result.stdout)


def wait_for(datadir, predicate, description, timeout=180):
    """Poll until every node reports one tip. A block can land between RPCs."""
    deadline = time.monotonic() + timeout
    last = None
    while time.monotonic() < deadline:
        document = status(datadir)
        last = document
        if document['synced'] and predicate(document):
            return document
        time.sleep(0.4)
    raise SystemExit(description + ': ' + json.dumps(last, default=str))


def parse_bin(argv):
    if not argv:
        return BIN
    if len(argv) == 2 and argv[0] == '--bin-dir':
        path = Path(argv[1])
        return path if path.is_absolute() else (Path.cwd() / path).resolve()
    raise SystemExit('usage: test_devnet.py [--bin-dir DIR]')


def verified_peers(node):
    return [peer for peer in node['peers']
            if peer['transport'] == 'xwing-v1' and peer['pq_auth'] == 'verified' and peer['pq']]


def main(argv=None):
    global BIN
    BIN = parse_bin(sys.argv[1:] if argv is None else argv)
    if not (BIN / 'elementsd').is_file():
        raise SystemExit('build elementsd at ' + str(BIN / 'elementsd'))
    datadir = Path(tempfile.mkdtemp(prefix='reliquiae-pqtest-devnet-', dir='/tmp'))
    os.chmod(datadir, 0o700)
    # up creates the root itself and refuses an existing directory.
    datadir.rmdir()
    try:
        foreign = Path(tempfile.mkdtemp(prefix='not-a-devnet-', dir='/tmp'))
        (foreign / 'keep').write_text('leave this')
        refused = run(foreign, 'reset', check=False)
        if refused.returncode == 0 or not (foreign / 'keep').is_file():
            raise SystemExit('reset deleted or accepted a directory it did not create')
        (foreign / 'keep').unlink()
        foreign.rmdir()

        # Slower than one status round-trip, so a poll can observe every node on the same tip.
        run(datadir, 'up', '--interval', '2', timeout=180)
        before = wait_for(datadir, lambda document: document['min_height'] >= 5, 'height did not reach 5')
        if len(before['nodes']) != 5:
            raise SystemExit('expected 5 nodes')
        nodes = {node['name']: node for node in before['nodes']}
        wallet = nodes.get('wallet')
        member0 = nodes.get('member0')
        if wallet is None or member0 is None:
            raise SystemExit('expected wallet and member0')
        if wallet['height'] != member0['height'] or wallet['height'] < 5:
            raise SystemExit('wallet height does not match member0 after 5 blocks')
        if len(verified_peers(wallet)) < 2:
            raise SystemExit('wallet does not have 2 verified pq peers: ' + json.dumps(wallet['peers']))
        for node in before['nodes']:
            if node['role'] != 'federation':
                continue
            if len(node['peers']) < 3:
                raise SystemExit(node['name'] + ' does not see the other members')
            for peer in node['peers']:
                if peer['transport'] != 'xwing-v1' or peer['pq_auth'] != 'verified' or not peer['pq']:
                    raise SystemExit('federation peer is not an authenticated xwing session: ' + json.dumps(peer))
        if not before['last_certificate'] or len(before['last_certificate']['signers']) != 3:
            raise SystemExit('missing 3-of-4 certificate')
        demo = run(datadir, 'demo', timeout=600)
        txid = None
        confirmations = None
        for line in demo.stdout.splitlines():
            if line.startswith('txid: '):
                txid = line.split(' ', 1)[1].strip()
            elif line.startswith('confirmations: '):
                confirmations = int(line.split(' ', 1)[1])
        if not txid:
            raise SystemExit('demo did not print a txid')
        if confirmations is None or confirmations < 1:
            raise SystemExit('demo payment was not certified in a block')
        after = wait_for(
            datadir,
            lambda document: document['height'] > before['height'],
            'demo did not advance a single chain',
            timeout=60)
        payee = Decimal(after['wallet_balance']['payee']['bitcoin'])
        payer = Decimal(after['wallet_balance']['payer']['bitcoin'])
        if payee != 1 or payer >= 50:
            raise SystemExit('unexpected wallet balance ' + json.dumps(after['wallet_balance']))
        if after['last_certificate']['signers'] and len(after['last_certificate']['signers']) != 3:
            raise SystemExit('certificate signers changed shape')
        log_text = (datadir / 'producer.log').read_text()
        if 'sendrawtransaction' in log_text or 'submitblock wallet' in log_text:
            raise SystemExit('producer copied state over RPC')
        relayed = [line for line in log_text.splitlines() if txid in line and 'P2P' in line]
        if not relayed:
            raise SystemExit('demo payment was not certified through P2P relay')
        print('STATUS')
        print(json.dumps(after, indent=2))
    finally:
        run(datadir, 'down', check=False)
        run(datadir, 'reset', check=False)
    remaining = processes_using(datadir)
    if remaining:
        raise SystemExit('owned processes still running:\n' + '\n'.join(remaining))
    if datadir.exists():
        raise SystemExit('reset left the datadir in place')
    print('devnet test passed')
    return 0


if __name__ == '__main__':
    sys.exit(main())
