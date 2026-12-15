#!/usr/bin/env python3
# Distributed under the MIT software license, see the accompanying file COPYING.
"""Bring the devnet up over P2P, wait for five blocks, pay, and confirm it stops.

The wallet must see member0's height through relay, and the demo payment must
be certified in a block without an RPC copy onto member0 or the wallet.
`up --snapshot` must write a v1 observer file and `down` must remove it.
"""
import json
import os
from pathlib import Path
import re
import shutil
import stat
import subprocess
import sys
import tempfile
import time
from decimal import Decimal


ROOT = Path(__file__).resolve().parents[2]
DEVNET = Path(__file__).resolve().parent / 'devnet.py'
BIN = ROOT / '.tmp' / 'build' / 'src'
GENESIS = 'c74f0fe9bb50b2755490fa2133b5de3880fdc9b7c85da4371d306cdd06263a03'
OBSERVER_SCHEMA = 'reliquiae-observer-snapshot/v1'
OBSERVER_MAX_BYTES = 256 * 1024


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


def fail(message):
    raise SystemExit(message)


def expect_keys(value, keys, label):
    if not isinstance(value, dict) or set(value) != set(keys):
        fail(label + ' keys')


def expect_u64(value, label):
    if type(value) is not int or value < 0 or value > 2**64 - 1:
        fail(label)


def expect_u32(value, label):
    if type(value) is not int or value < 0 or value > 2**32 - 1:
        fail(label)


def expect_u8(value, label):
    if type(value) is not int or value < 0 or value > 255:
        fail(label)


def expect_i64(value, label):
    if type(value) is not int or value < -2**63 or value > 2**63 - 1:
        fail(label)


def expect_hex64(value, label):
    if not isinstance(value, str) or re.fullmatch(r'[0-9a-f]{64}', value) is None:
        fail(label)


def walk_strings(value, where):
    if isinstance(value, str):
        if ':' in value or '127.0.0.1' in value:
            fail('snapshot string has a port or address at ' + where)
        if '/' in value and value != OBSERVER_SCHEMA:
            fail('snapshot string has a path at ' + where)
        return
    if isinstance(value, list):
        for index, item in enumerate(value):
            walk_strings(item, where + '[' + str(index) + ']')
        return
    if isinstance(value, dict):
        for key, item in value.items():
            if not isinstance(key, str) or ':' in key:
                fail('snapshot key refused at ' + where)
            walk_strings(item, where + '.' + key)
        return
    if value is None or type(value) is bool or type(value) is int:
        return
    fail('snapshot has an unexpected type at ' + where)


def validate_snapshot(path):
    """Check one observer file against reliquiae-observer-snapshot/v1."""
    info = path.lstat()
    if not stat.S_ISREG(info.st_mode):
        fail('snapshot is not a regular file')
    if stat.S_IMODE(info.st_mode) != 0o600:
        fail('snapshot mode is ' + oct(stat.S_IMODE(info.st_mode)))
    parent = path.parent.stat()
    if parent.st_uid != os.geteuid() or stat.S_IMODE(parent.st_mode) != 0o700:
        fail('snapshot directory is not mode 0700 owned by the current user')
    raw = path.read_bytes()
    if len(raw) > OBSERVER_MAX_BYTES:
        fail('snapshot exceeds 256 KiB')
    if b'127.0.0.1' in raw or re.search(br'"[^"\\\n]*:\d+', raw):
        fail('snapshot contains an address or port string')
    try:
        text = raw.decode('utf-8')
        document, end = json.JSONDecoder().raw_decode(text)
    except (UnicodeError, json.JSONDecodeError) as exc:
        fail('snapshot is not one UTF-8 JSON object: ' + exc.__class__.__name__)
    if text[end:].strip():
        fail('snapshot has trailing data')
    walk_strings(document, 'snapshot')
    expect_keys(document, (
        'schema', 'chain', 'lab', 'value', 'genesis', 'generation', 'snapshot_id',
        'written_at', 'sync', 'network', 'policy', 'blocks', 'mempool', 'federation', 'peg',
    ), 'snapshot')
    if document['schema'] != OBSERVER_SCHEMA or document['chain'] != 'reliquiae-pqtest':
        fail('snapshot schema or chain')
    if document['lab'] is not True or document['value'] != 'none':
        fail('snapshot lab or value')
    if document['genesis'] != GENESIS:
        fail('snapshot genesis')
    expect_u64(document['generation'], 'generation')
    if not 10**12 <= document['generation'] <= 10**14:
        fail('generation is not a unix millisecond timestamp')
    expect_u64(document['snapshot_id'], 'snapshot_id')
    if document['snapshot_id'] < 1:
        fail('snapshot_id')
    expect_i64(document['written_at'], 'written_at')
    if abs(document['written_at'] - int(time.time())) > 180:
        fail('written_at is not current')
    expect_keys(document['sync'], ('height', 'best_hash', 'headers', 'initial_download'), 'sync')
    expect_u64(document['sync']['height'], 'sync.height')
    expect_hex64(document['sync']['best_hash'], 'sync.best_hash')
    expect_u64(document['sync']['headers'], 'sync.headers')
    if type(document['sync']['initial_download']) is not bool:
        fail('sync.initial_download')
    if document['sync']['headers'] < document['sync']['height']:
        fail('headers behind height')
    expect_keys(document['network'], ('peers', 'counts'), 'network')
    peers = document['network']['peers']
    if not isinstance(peers, list) or len(peers) > 32:
        fail('peers')
    aliases = []
    pq = verified = 0
    for peer in peers:
        expect_keys(peer, ('alias', 'direction', 'transport', 'pq', 'pq_auth', 'height'), 'peer')
        if re.fullmatch(r'peer-[1-9][0-9]*', peer['alias']) is None:
            fail('peer alias')
        aliases.append(peer['alias'])
        if peer['direction'] not in ('inbound', 'outbound'):
            fail('peer direction')
        if peer['transport'] not in ('xwing-v1', 'v1'):
            fail('peer transport')
        if type(peer['pq']) is not bool:
            fail('peer pq')
        if peer['pq_auth'] not in ('verified', 'none'):
            fail('peer pq_auth')
        if peer['height'] is None:
            pass
        else:
            expect_u64(peer['height'], 'peer height')
        if peer['pq']:
            pq += 1
            if peer['pq_auth'] == 'verified':
                verified += 1
    if len(aliases) != len(set(aliases)):
        fail('peer aliases are not unique')
    counts = document['network']['counts']
    expect_keys(counts, ('total', 'pq', 'pq_verified'), 'counts')
    expect_u32(counts['total'], 'counts.total')
    expect_u32(counts['pq'], 'counts.pq')
    expect_u32(counts['pq_verified'], 'counts.pq_verified')
    if counts['total'] <= 32 and counts['total'] != len(peers):
        fail('peer counts do not match the peer list')
    if counts['pq'] != pq or counts['pq_verified'] != verified:
        fail('pq counts')
    if counts['pq_verified'] > counts['pq'] or counts['pq'] > counts['total']:
        fail('pq count order')
    policy = document['policy']
    expect_keys(policy, ('connections', 'block_signing', 'spend_signatures'), 'policy')
    if policy != {
        'connections': 'xwing-v1',
        'block_signing': 'hybrid-3-of-4',
        'spend_signatures': 'hybrid-v3',
    }:
        fail('policy')
    blocks = document['blocks']
    if not isinstance(blocks, list) or not blocks or len(blocks) > 20:
        fail('blocks')
    for index, block in enumerate(blocks):
        expect_keys(block, ('height', 'hash', 'time', 'tx_count', 'size', 'signers'), 'block')
        expect_u64(block['height'], 'block height')
        expect_hex64(block['hash'], 'block hash')
        expect_i64(block['time'], 'block time')
        expect_u32(block['tx_count'], 'block tx_count')
        expect_u32(block['size'], 'block size')
        if block['tx_count'] < 1 or block['size'] < 1:
            fail('block size')
        if not isinstance(block['signers'], list) or len(block['signers']) > 4:
            fail('block signers')
        previous = -1
        for slot in block['signers']:
            expect_u8(slot, 'signer slot')
            if slot <= previous or slot > 3:
                fail('signer slots are not ascending roster slots')
            previous = slot
        if index and block['height'] != blocks[index - 1]['height'] - 1:
            fail('blocks are not newest-first')
    if blocks[0]['height'] != document['sync']['height'] or blocks[0]['hash'] != document['sync']['best_hash']:
        fail('tip block does not match sync')
    mempool = document['mempool']
    expect_keys(mempool, ('count', 'vbytes'), 'mempool')
    expect_u32(mempool['count'], 'mempool count')
    expect_u64(mempool['vbytes'], 'mempool vbytes')
    federation = document['federation']
    expect_keys(federation, ('threshold', 'size', 'members', 'last_signers'), 'federation')
    if federation['threshold'] != 3 or federation['size'] != 4:
        fail('federation shape')
    members = federation['members']
    if not isinstance(members, list) or len(members) != 4:
        fail('federation members')
    for slot, member in enumerate(members):
        expect_keys(member, ('slot', 'alias', 'reachable'), 'member')
        if member['slot'] != slot or member['alias'] != 'member-' + str(slot):
            fail('member alias')
        if type(member['reachable']) is not bool:
            fail('member reachable')
    if federation['last_signers'] != blocks[0]['signers']:
        fail('last_signers')
    peg = document['peg']
    expect_keys(peg, ('enabled', 'parent'), 'peg')
    if type(peg['enabled']) is not bool:
        fail('peg.enabled')
    if peg['enabled']:
        if peg['parent'] != 'bitcoin-regtest':
            fail('peg parent')
    elif peg['parent'] is not None:
        fail('disabled peg must have a null parent')
    return document


def wait_snapshot(path, predicate, timeout=90):
    deadline = time.monotonic() + timeout
    last = None
    while time.monotonic() < deadline:
        if path.is_file():
            try:
                document = validate_snapshot(path)
            except SystemExit as exc:
                last = str(exc)
            else:
                last = document['snapshot_id']
                if predicate(document):
                    return document
        time.sleep(0.4)
    fail('snapshot: ' + str(last))


def ready_snapshot(document):
    if document['sync']['height'] < 5 or document['peg']['enabled'] or document['peg']['parent'] is not None:
        return False
    if len(document['blocks'][0]['signers']) != 3:
        return False
    peers = document['network']['peers']
    if len(peers) < 2:
        return False
    return all(peer['transport'] == 'xwing-v1' and peer['pq'] and peer['pq_auth'] == 'verified'
               for peer in peers) and all(member['reachable'] for member in document['federation']['members'])


def main(argv=None):
    global BIN
    BIN = parse_bin(sys.argv[1:] if argv is None else argv)
    if not (BIN / 'reliquiaed').is_file():
        raise SystemExit('build reliquiaed at ' + str(BIN / 'reliquiaed'))
    datadir = Path(tempfile.mkdtemp(prefix='reliquiae-pqtest-devnet-', dir='/tmp'))
    os.chmod(datadir, 0o700)
    # up creates the root itself and refuses an existing directory.
    datadir.rmdir()
    snapdir = Path(tempfile.mkdtemp(prefix='reliquiae-observer-', dir='/tmp'))
    os.chmod(snapdir, 0o700)
    snapshot = snapdir / 'nested' / 'observer.json'
    try:
        foreign = Path(tempfile.mkdtemp(prefix='not-a-devnet-', dir='/tmp'))
        (foreign / 'keep').write_text('leave this')
        refused = run(foreign, 'reset', check=False)
        if refused.returncode == 0 or not (foreign / 'keep').is_file():
            raise SystemExit('reset deleted or accepted a directory it did not create')
        (foreign / 'keep').unlink()
        foreign.rmdir()

        planted = snapdir / 'planted.json'
        planted.write_text('leave this file')
        os.chmod(planted, 0o600)
        link = snapdir / 'link.json'
        link.symlink_to(planted)
        refused = run(datadir, 'up', '--interval', '2', '--snapshot', str(link), check=False, timeout=60)
        if refused.returncode == 0 or datadir.exists() or planted.read_text() != 'leave this file':
            raise SystemExit('up accepted a symlinked snapshot path')
        if 'symlink' not in refused.stderr:
            raise SystemExit('symlink refusal did not say why: ' + refused.stderr)
        link.unlink()
        planted.unlink()
        loose = snapdir / 'loose'
        loose.mkdir()
        os.chmod(loose, 0o755)
        refused = run(datadir, 'up', '--interval', '2', '--snapshot', str(loose / 'observer.json'),
                      check=False, timeout=60)
        if refused.returncode == 0 or datadir.exists():
            raise SystemExit('up accepted a snapshot directory that is not mode 0700')
        if '0700' not in refused.stderr:
            raise SystemExit('mode refusal did not say why: ' + refused.stderr)
        loose.rmdir()

        # Slower than one status round-trip, so a poll can observe every node on the same tip.
        run(datadir, 'up', '--interval', '2', '--snapshot', str(snapshot), timeout=180)
        if stat.S_IMODE(snapshot.parent.stat().st_mode) != 0o700 or snapshot.parent.stat().st_uid != os.geteuid():
            raise SystemExit('snapshot parent was not created mode 0700')
        before = wait_for(datadir, lambda document: document['min_height'] >= 5, 'height did not reach 5')
        first = wait_snapshot(snapshot, ready_snapshot, timeout=60)
        second = wait_snapshot(
            snapshot,
            lambda document: document['snapshot_id'] > first['snapshot_id'] and
            document['generation'] == first['generation'] and ready_snapshot(document),
            timeout=30)
        generation = second['generation']
        later = snapdir / 'nested' / 'later.json'
        run(datadir, 'snapshot', str(later), timeout=120)
        if snapshot.exists():
            raise SystemExit('snapshot command left the previous file')
        moved = wait_snapshot(
            later,
            lambda document: document['snapshot_id'] > second['snapshot_id'] and
            document['generation'] == generation and ready_snapshot(document),
            timeout=30)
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
        concealed = wait_snapshot(
            later,
            lambda document: document['snapshot_id'] >= moved['snapshot_id'] and
            document['generation'] == generation,
            timeout=30)
        raw = later.read_bytes()
        leaked = [item for item in (txid, 'payer', 'payee', '127.0.0.1', str(datadir), str(snapdir))
                  if item.encode() in raw]
        if leaked:
            raise SystemExit('snapshot leaked private text: ' + ', '.join(leaked))
        if concealed['snapshot_id'] < moved['snapshot_id']:
            raise SystemExit('snapshot_id went backwards')
        print('STATUS')
        print(json.dumps(after, indent=2))
        run(datadir, 'down', timeout=60)
        if later.exists() or snapshot.exists():
            raise SystemExit('down left the snapshot in place')
        run(datadir, 'reset', timeout=60)
        run(datadir, 'up', '--interval', '2', '--snapshot', str(snapshot), timeout=180)
        restarted = wait_snapshot(snapshot, lambda document: document['sync']['height'] >= 1, timeout=90)
        if restarted['generation'] == generation:
            raise SystemExit('generation did not change across a restart')
        restarted_next = wait_snapshot(
            snapshot,
            lambda document: document['snapshot_id'] > restarted['snapshot_id'] and
            document['generation'] == restarted['generation'],
            timeout=30)
        if restarted_next['generation'] == generation:
            raise SystemExit('generation did not change across a restart')
        run(datadir, 'down', timeout=60)
        if snapshot.exists():
            raise SystemExit('down left the snapshot in place')
        print('snapshot contract passed')
    finally:
        run(datadir, 'down', check=False)
        run(datadir, 'reset', check=False)
        shutil.rmtree(snapdir, ignore_errors=True)
    remaining = processes_using(datadir)
    if remaining:
        raise SystemExit('owned processes still running:\n' + '\n'.join(remaining))
    if datadir.exists():
        raise SystemExit('reset left the datadir in place')
    print('devnet test passed')
    return 0


if __name__ == '__main__':
    sys.exit(main())
