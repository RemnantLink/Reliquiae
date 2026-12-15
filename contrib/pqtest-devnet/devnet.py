#!/usr/bin/env python3
# Distributed under the MIT software license, see the accompanying file COPYING.
"""Loopback reliquiae-pqtest devnet: four federation members and one wallet relay.

Python 3 standard library only. Block certificates come from the member nodes'
signpqshare RPC (public C2a fixtures). `up` starts the wallet first, reads its
pq_identity, and pins that commitment on every member with -pqpeer. Members
keep -pqrequireauth=1 and still accept the roster. The wallet addnodes at
least two members. Blocks and transactions move between the wallet and the
federation only over P2P. The producer submits each block to member0 and
times out with an error if the wallet does not receive it, or if a wallet
transaction never arrives on member0. `up --snapshot` (or a later `snapshot`
command) makes that producer write a RemnantLink observer snapshot from the
wallet relay after every block interval.
"""
import argparse
import base64
import fcntl
import json
import os
from pathlib import Path
import secrets
import shutil
import signal
import socket
import stat
import subprocess
import sys
import threading
import time
from decimal import Decimal
from urllib.parse import quote


CHAIN = 'reliquiae-pqtest'
MARKER_NAME = 'RELIQUIAE_PQTEST_DEVNET'
MARKER_MAGIC = 'reliquiae-pqtest-devnet'
SCHEMA = 'reliquiae-pqtest-devnet/v1'
# Consensus coinbase maturity. One paying block plus this many successors.
COINBASE_MATURITY = 100
MEMBERS = 4
# member0 builds the templates, so the wallet always dials it plus the next slot.
WALLET_PEERS = 2
# Localhost inventory trickle is a couple of seconds. Fail visibly past this.
RELAY_TIMEOUT = 30
OBSERVER_SCHEMA = 'reliquiae-observer-snapshot/v1'
OBSERVER_MAX_BYTES = 256 * 1024
OBSERVER_PEERS = 32
OBSERVER_BLOCKS = 20
# No parent daemon is started. node_args keeps peg validation off, and the
# observer snapshot reports that (enabled false, parent null).
PEG_ENABLED = False


class DevnetError(RuntimeError):
    pass


class SnapshotError(DevnetError):
    """Snapshot path or document was refused. The message contains no RPC text."""


def repo_root():
    return Path(__file__).resolve().parents[2]


def default_datadir():
    base = os.environ.get('TMPDIR') or '/tmp'
    return Path(base) / 'reliquiae-pqtest-devnet'


def resolve_dir(path):
    path = Path(path).expanduser()
    if path.is_symlink():
        raise DevnetError('refusing a symlink: ' + str(path))
    return path.resolve()


def ensure_outside_repo(path):
    root = repo_root()
    if path == root or root in path.parents:
        raise DevnetError('datadir must be outside the repository: ' + str(path))
    if len(path.parts) < 3:
        raise DevnetError('datadir root is too broad: ' + str(path))


def state_path(root):
    return root / 'devnet.json'


def marker_path(root):
    return root / MARKER_NAME


def write_marker(root):
    path = marker_path(root)
    path.write_text(MARKER_MAGIC + '\n' + str(root) + '\n')
    os.chmod(path, 0o600)


def check_marker(root):
    path = marker_path(root)
    if not path.is_file():
        raise DevnetError('no devnet marker; refusing to touch ' + str(root))
    lines = path.read_text().splitlines()
    if len(lines) < 2 or lines[0] != MARKER_MAGIC or lines[1] != str(root):
        raise DevnetError('marker was not written by devnet.py for ' + str(root))


def load_state(root):
    check_marker(root)
    path = state_path(root)
    if not path.is_file():
        raise DevnetError('devnet state is missing')
    return json.loads(path.read_text())


def save_state(root, state):
    path = state_path(root)
    temporary = path.with_suffix('.json.tmp')
    temporary.write_text(json.dumps(state, indent=2) + '\n')
    os.chmod(temporary, 0o600)
    temporary.replace(path)


def locked_update(root, mutate):
    """Reload, mutate, and replace devnet.json. The producer and `up` both write it."""
    lock_path = root / 'devnet.lock'
    with open(lock_path, 'a+') as lock:
        fcntl.flock(lock.fileno(), fcntl.LOCK_EX)
        try:
            state = json.loads(state_path(root).read_text())
            mutate(state)
            save_state(root, state)
            return state
        finally:
            fcntl.flock(lock.fileno(), fcntl.LOCK_UN)


def command_of(pid):
    result = subprocess.run(['ps', '-p', str(pid), '-o', 'command='], text=True, capture_output=True)
    return result.stdout.strip()


def owned(pid, root):
    command = command_of(pid)
    if not command or str(root) not in command:
        return False
    return 'reliquiaed' in command or 'devnet.py' in command


def free_port():
    with socket.socket() as sock:
        sock.bind(('127.0.0.1', 0))
        return sock.getsockname()[1]


class Rpc:
    def __init__(self, port, datadir):
        self.port = port
        self.cookie_path = Path(datadir) / CHAIN / '.cookie'
        self._auth = None

    def _header(self):
        if self._auth is None:
            cookie = self.cookie_path.read_text().strip()
            self._auth = base64.b64encode(cookie.encode()).decode()
        return {'Authorization': 'Basic ' + self._auth, 'Content-Type': 'application/json'}

    def call(self, method, *params, wallet=None, named=None, timeout=60):
        body = {'jsonrpc': '1.0', 'id': 'devnet', 'method': method}
        body['params'] = named if named is not None else list(params)
        path = '/' if not wallet else '/wallet/' + quote(wallet)
        payload = json.dumps(body).encode()
        last = None
        for _ in range(3):
            try:
                import http.client
                conn = http.client.HTTPConnection('127.0.0.1', self.port, timeout=timeout)
                conn.request('POST', path, payload, self._header())
                response = conn.getresponse()
                data = response.read()
                conn.close()
                parsed = json.loads(data.decode() or 'null', parse_float=Decimal)
                error = parsed.get('error') if isinstance(parsed, dict) else None
                if error:
                    if error.get('code') == -28:
                        last = error.get('message')
                        time.sleep(0.2)
                        continue
                    raise DevnetError(method + ': ' + str(error.get('message', error)))
                return parsed.get('result') if isinstance(parsed, dict) else parsed
            except DevnetError:
                raise
            except (OSError, json.JSONDecodeError, KeyError) as exc:
                last = exc
                time.sleep(0.2)
        raise DevnetError(method + ' failed: ' + str(last))


def wait_until(predicate, description, timeout):
    deadline = time.monotonic() + timeout
    last = None
    while time.monotonic() < deadline:
        try:
            if predicate():
                return
        except (DevnetError, OSError, json.JSONDecodeError) as exc:
            last = exc
        time.sleep(0.2)
    raise DevnetError('timed out waiting for ' + description + ('' if last is None else ': ' + str(last)))


def node_args(binary, datadir, p2p, rpc, extra):
    return [
        str(binary), '-chain=' + CHAIN, '-datadir=' + str(datadir),
        '-server=1', '-listen=1', '-bind=127.0.0.1:' + str(p2p), '-port=' + str(p2p),
        '-rpcbind=127.0.0.1', '-rpcallowip=127.0.0.1', '-rpcport=' + str(rpc),
        '-connect=0', '-dnsseed=0', '-dns=0', '-discover=0', '-listenonion=0',
        '-fixedseeds=0', '-upnp=0', '-natpmp=0', '-peertimeout=999999999',
        '-fallbackfee=0.0002', '-minrelaytxfee=0.00001',
        '-validatepegin=' + ('1' if PEG_ENABLED else '0'),
        '-printtoconsole=0',
    ] + extra


def start_node(binary, root, name, extra):
    datadir = root / name
    datadir.mkdir(mode=0o700)
    p2p, rpc = free_port(), free_port()
    log = open(datadir / 'stdout.log', 'ab')
    process = subprocess.Popen(
        node_args(binary, datadir, p2p, rpc, extra),
        stdout=log, stderr=subprocess.STDOUT, start_new_session=True)
    log.close()
    return {
        'name': name,
        'role': 'federation' if name.startswith('member') else 'relay',
        'slot': int(name.removeprefix('member')) if name.startswith('member') else None,
        'datadir': str(datadir),
        'p2p': p2p,
        'rpc': rpc,
        'pid': process.pid,
        'listen': '127.0.0.1:' + str(p2p),
    }


def rpc_for(node):
    return Rpc(node['rpc'], node['datadir'])


def stop_pid(pid, root):
    if not owned(pid, root):
        return
    os.kill(pid, signal.SIGTERM)
    deadline = time.monotonic() + 20
    while time.monotonic() < deadline:
        if not owned(pid, root):
            return
        time.sleep(0.2)
    if owned(pid, root):
        os.kill(pid, signal.SIGKILL)


def stop_recorded(root):
    path = state_path(root)
    if not path.is_file():
        return
    state = json.loads(path.read_text())
    # Ask the producer to leave its loop, then stop only the pids this devnet recorded.
    control = state.get('control')
    if control:
        try:
            control_call(control['host'], control['port'],
                         {'token': state['token'], 'cmd': 'stop'}, timeout=5)
        except (OSError, json.JSONDecodeError, DevnetError):
            pass
    producer = state.get('producer_pid')
    if producer:
        try:
            stop_pid(producer, root)
        except ProcessLookupError:
            pass
    for node in state.get('nodes', []):
        try:
            rpc_for(node).call('stop', timeout=10)
        except (DevnetError, OSError):
            pass
    for pid in state.get('pids', []):
        try:
            stop_pid(pid, root)
        except ProcessLookupError:
            pass


def block_txids(block):
    found = []
    for item in block.get('tx') or []:
        found.append(item.get('txid', '') if isinstance(item, dict) else item)
    return found


def certificate(block):
    witness = block.get('signblock_witness_hex')
    if not isinstance(witness, list) or not witness:
        return None
    bitmap = int(witness[0], 16)
    return [i for i in range(MEMBERS) if bitmap & (1 << i)]


def normalize_snapshot_path(path):
    raw = os.path.expanduser(str(path))
    if not raw or '\x00' in raw:
        raise SnapshotError('snapshot path refused')
    if not os.path.isabs(raw):
        raw = os.path.join(os.getcwd(), raw)
    return Path(os.path.normpath(raw))


def prepare_snapshot_path(path):
    """Parent directory is mode 0700 and owned by this user. Symlinks are refused.

    The immediate parent and the file itself must not be symlinks. A missing
    parent is created mode 0700. Ancestor symlinks such as macOS /tmp are left
    alone so the new directory can be created there.
    """
    candidate = normalize_snapshot_path(path)
    if candidate.name in ('', '.', '..'):
        raise SnapshotError('snapshot path refused')
    parent = candidate.parent
    if parent == candidate:
        raise SnapshotError('snapshot path refused')
    if candidate.is_symlink():
        raise SnapshotError('refusing a symlink: ' + str(candidate))
    if not parent.exists():
        if parent.is_symlink():
            raise SnapshotError('refusing a symlink: ' + str(parent))
        try:
            os.mkdir(parent, 0o700)
        except FileExistsError:
            pass
        os.chmod(parent, 0o700)
    if parent.is_symlink() or not parent.is_dir():
        raise SnapshotError('refusing a symlink: ' + str(parent))
    directory = parent.stat()
    if directory.st_uid != os.geteuid():
        raise SnapshotError('snapshot directory is not owned by the current user')
    if stat.S_IMODE(directory.st_mode) != 0o700:
        raise SnapshotError('snapshot directory must be mode 0700')
    if candidate.exists():
        current = candidate.lstat()
        if stat.S_ISLNK(current.st_mode) or not stat.S_ISREG(current.st_mode):
            raise SnapshotError('refusing a symlink: ' + str(candidate))
        if current.st_uid != os.geteuid():
            raise SnapshotError('snapshot file is not owned by the current user')
    return candidate


def remove_snapshot_file(path):
    """Unlink a regular snapshot this user owns. A symlink is left in place."""
    if not path:
        return False
    candidate = Path(path)
    try:
        info = candidate.lstat()
    except OSError:
        return False
    if not stat.S_ISREG(info.st_mode) or info.st_uid != os.geteuid():
        return False
    try:
        candidate.unlink()
    except OSError:
        return False
    return True


def cleanup_snapshot(root):
    path = state_path(root)
    if not path.is_file():
        return False
    try:
        state = json.loads(path.read_text())
    except (OSError, json.JSONDecodeError):
        return False
    return remove_snapshot_file(state.get('snapshot'))


def atomic_write_snapshot(path, payload):
    """Write payload via a temp file in the same directory, fsync, then rename."""
    if len(payload) > OBSERVER_MAX_BYTES:
        raise SnapshotError('snapshot exceeds 256 KiB')
    parent = path.parent
    name = path.name
    temporary = '.' + name + '.' + secrets.token_hex(8) + '.tmp'
    dir_flags = os.O_RDONLY | os.O_DIRECTORY
    if hasattr(os, 'O_NOFOLLOW'):
        dir_flags |= os.O_NOFOLLOW
    try:
        directory = os.open(str(parent), dir_flags)
    except OSError:
        raise SnapshotError('snapshot path refused') from None
    handle = None
    try:
        file_flags = os.O_WRONLY | os.O_CREAT | os.O_EXCL
        if hasattr(os, 'O_NOFOLLOW'):
            file_flags |= os.O_NOFOLLOW
        handle = os.open(temporary, file_flags, 0o600, dir_fd=directory)
        os.fchmod(handle, 0o600)
        offset = 0
        while offset < len(payload):
            written = os.write(handle, payload[offset:])
            if written <= 0:
                raise SnapshotError('snapshot unavailable')
            offset += written
        os.fsync(handle)
        os.close(handle)
        handle = None
        try:
            current = os.lstat(name, dir_fd=directory)
        except FileNotFoundError:
            current = None
        if current is not None and (stat.S_ISLNK(current.st_mode) or not stat.S_ISREG(current.st_mode)):
            raise SnapshotError('refusing a symlink: ' + str(path))
        os.replace(temporary, name, src_dir_fd=directory, dst_dir_fd=directory)
        os.fsync(directory)
    except SnapshotError:
        if handle is not None:
            os.close(handle)
        try:
            os.unlink(temporary, dir_fd=directory)
        except OSError:
            pass
        raise
    except OSError:
        if handle is not None:
            os.close(handle)
        try:
            os.unlink(temporary, dir_fd=directory)
        except OSError:
            pass
        raise SnapshotError('snapshot path refused') from None
    finally:
        os.close(directory)


def as_u64(value):
    if type(value) is not int or value < 0 or value > 2**64 - 1:
        raise SnapshotError('snapshot unavailable')
    return value


def as_u32(value):
    if type(value) is not int or value < 0 or value > 2**32 - 1:
        raise SnapshotError('snapshot unavailable')
    return value


def as_i64(value):
    if type(value) is not int or value < -2**63 or value > 2**63 - 1:
        raise SnapshotError('snapshot unavailable')
    return value


def is_hex64(value):
    return isinstance(value, str) and len(value) == 64 and all(ch in '0123456789abcdef' for ch in value)


def forbid_observer_text(value):
    if isinstance(value, str):
        if ':' in value or '127.0.0.1' in value or '\\' in value:
            raise SnapshotError('snapshot unavailable')
        if '/' in value and value != OBSERVER_SCHEMA:
            raise SnapshotError('snapshot unavailable')
        return
    if isinstance(value, list):
        for item in value:
            forbid_observer_text(item)
        return
    if isinstance(value, dict):
        for key, item in value.items():
            if type(key) is not str or ':' in key or '/' in key:
                raise SnapshotError('snapshot unavailable')
            forbid_observer_text(item)
        return
    if value is None or type(value) is bool or type(value) is int:
        return
    raise SnapshotError('snapshot unavailable')


def encode_observer(document):
    forbid_observer_text(document)
    text = json.dumps(document, indent=2, allow_nan=False, ensure_ascii=True) + '\n'
    if '127.0.0.1' in text:
        raise SnapshotError('snapshot unavailable')
    payload = text.encode('utf-8')
    if len(payload) > OBSERVER_MAX_BYTES:
        raise SnapshotError('snapshot exceeds 256 KiB')
    return payload


def amount_map(value):
    if not isinstance(value, dict):
        return {'value': format(value, 'f') if isinstance(value, Decimal) else str(value)}
    rendered = {}
    for key, amount in value.items():
        rendered[key] = format(amount, 'f') if isinstance(amount, Decimal) else str(amount)
    return rendered


def status_document(root):
    state = load_state(root)
    nodes_out = []
    balances = {}
    for node in state['nodes']:
        rpc = rpc_for(node)
        info = rpc.call('getblockchaininfo')
        mempool = rpc.call('getmempoolinfo')
        peers = []
        for peer in rpc.call('getpeerinfo'):
            peers.append({
                'addr': peer.get('addr'),
                'transport': peer.get('transport_protocol_type'),
                'pq_auth': peer.get('pq_auth'),
                'pq': peer.get('pq'),
                'version': peer.get('version'),
                'inbound': peer.get('inbound'),
            })
        entry = {
            'name': node['name'],
            'role': node['role'],
            'slot': node['slot'],
            'listen': node['listen'],
            'height': info['blocks'],
            'best_hash': info['bestblockhash'],
            'mempool_size': mempool['size'],
            'pq_identity': rpc.call('getnetworkinfo').get('pq_identity', ''),
            'peers': peers,
        }
        if node['role'] == 'relay':
            wallets = {}
            for name in rpc.call('listwallets'):
                wallets[name] = amount_map(rpc.call('getbalance', wallet=name))
            entry['wallets'] = sorted(wallets)
            balances = wallets
        nodes_out.append(entry)
    reference = nodes_out[0]
    hashes = {item['best_hash'] for item in nodes_out}
    tip = rpc_for(state['nodes'][0]).call('getblock', reference['best_hash'], 1)
    signers = certificate(tip) if reference['height'] else None
    document = {
        'schema': SCHEMA,
        'chain': reference and rpc_for(state['nodes'][0]).call('getblockchaininfo')['chain'],
        'height': reference['height'],
        'best_hash': reference['best_hash'],
        'min_height': min(item['height'] for item in nodes_out),
        'synced': len(hashes) == 1,
        'mempool_size': reference['mempool_size'],
        'interval_seconds': state['interval_seconds'],
        'block_producer': bool(state.get('producer_pid')) and owned(state['producer_pid'], root),
        'last_certificate': None if not signers else {
            'height': tip['height'],
            'hash': tip['hash'],
            'signers': signers,
        },
        'wallet_balance': balances or None,
        'nodes': nodes_out,
    }
    # chain was queried twice; fill it from the tip's chain field when present.
    document['chain'] = tip.get('chain', CHAIN) if isinstance(tip, dict) else CHAIN
    if 'chain' not in tip:
        document['chain'] = rpc_for(state['nodes'][0]).call('getblockchaininfo')['chain']
    return document


def control_call(host, port, payload, timeout=300):
    with socket.create_connection((host, port), timeout=timeout) as sock:
        sock.settimeout(timeout)
        sock.sendall((json.dumps(payload) + '\n').encode())
        buf = b''
        while b'\n' not in buf:
            chunk = sock.recv(1 << 20)
            if not chunk:
                break
            buf += chunk
    if not buf:
        raise DevnetError('producer closed the control connection')
    return json.loads(buf.decode(), parse_float=Decimal)


def cmd_up(root, bindir, interval, snapshot_path=None):
    ensure_outside_repo(root)
    prepared_snapshot = None
    if snapshot_path is not None:
        prepared_snapshot = str(prepare_snapshot_path(snapshot_path))
    if root.exists():
        raise DevnetError('datadir already exists; run down and reset first: ' + str(root))
    reliquiaed = bindir / 'reliquiaed'
    if not reliquiaed.is_file() or not os.access(reliquiaed, os.X_OK):
        raise DevnetError('missing executable reliquiaed in ' + str(bindir))
    root.mkdir(mode=0o700)
    try:
        write_marker(root)
        state = {
            'interval_seconds': interval,
            'token': secrets.token_hex(16),
            'pids': [],
            'nodes': [],
            'mock_time': int(time.time()),
            'generation': time.time_ns() // 1_000_000,
            'peg_enabled': PEG_ENABLED,
        }
        if prepared_snapshot is not None:
            state['snapshot'] = prepared_snapshot
        save_state(root, state)
        # The wallet has to be up first: its pq_identity is a -pqpeer pin on every member.
        wallet = start_node(reliquiaed, root, 'wallet', [
            '-anyonecanspendaremine=0', '-unsafesqlitesync=1', '-walletrbf=0'])
        state['nodes'].append(wallet)
        state['pids'].append(wallet['pid'])
        save_state(root, state)
        wallet_rpc = rpc_for(wallet)
        wait_until(lambda: wallet_rpc.call('getblockchaininfo')['chain'] == CHAIN, 'wallet RPC', 90)
        identity = (wallet_rpc.call('getnetworkinfo').get('pq_identity') or '').lower()
        if len(identity) != 64 or any(ch not in '0123456789abcdef' for ch in identity):
            raise DevnetError('wallet pq_identity is not a 64-hex commitment')
        members = []
        for slot in range(MEMBERS):
            node = start_node(reliquiaed, root, 'member' + str(slot), [
                '-pqmember=' + str(slot), '-pqrequireauth=1', '-pqpeer=' + identity,
                '-disablewallet=1'])
            members.append(node)
            state['pids'].append(node['pid'])
            # member0 stays nodes[0]. status reads the template chain from there.
            state['nodes'] = members + [wallet]
            save_state(root, state)
        for node in members:
            rpc = rpc_for(node)
            wait_until(lambda rpc=rpc: rpc.call('getblockchaininfo')['chain'] == CHAIN,
                       node['name'] + ' RPC', 90)
        for index, node in enumerate(members):
            rpc = rpc_for(node)
            for other in members[index + 1:]:
                rpc.call('addnode', '127.0.0.1:' + str(other['p2p']), 'add')
        for other in members[:WALLET_PEERS]:
            wallet_rpc.call('addnode', '127.0.0.1:' + str(other['p2p']), 'add')

        def authenticated(peers):
            return [peer for peer in peers
                    if peer.get('transport_protocol_type') == 'xwing-v1' and
                    peer.get('pq_auth') == 'verified' and peer.get('pq') and peer.get('version', 0)]

        def meshed():
            for node in members:
                if len(authenticated(rpc_for(node).call('getpeerinfo'))) < MEMBERS - 1:
                    return False
            return True

        def wallet_linked():
            return len(authenticated(wallet_rpc.call('getpeerinfo'))) >= WALLET_PEERS

        wait_until(meshed, 'federation handshake', 60)
        wait_until(wallet_linked, 'wallet verified pq peers', 60)
        # Do not inherit up's stdout pipe. A captured `up` would otherwise wait forever.
        producer_log = open(root / 'producer-stderr.log', 'ab')
        producer = subprocess.Popen(
            [sys.executable, str(Path(__file__).resolve()), '_produce', '--datadir-root', str(root)],
            stdout=producer_log, stderr=subprocess.STDOUT, start_new_session=True)
        producer_log.close()

        def remember(current):
            current['producer_pid'] = producer.pid
            if producer.pid not in current['pids']:
                current['pids'].append(producer.pid)

        state = locked_update(root, remember)
        wait_until(lambda: load_state(root).get('control'), 'producer control socket', 30)
        control = load_state(root)['control']
        reply = control_call(control['host'], control['port'],
                             {'token': state['token'], 'cmd': 'ping'}, timeout=10)
        if not reply.get('ok'):
            raise DevnetError('producer ping failed')
    except Exception:
        stop_recorded(root)
        cleanup_snapshot(root)
        raise
    print('devnet up: ' + str(root))
    print('members 0..3 on 127.0.0.1, wallet linked over P2P, block interval ' + str(interval) + 's')
    if prepared_snapshot is not None:
        print('observer snapshot: ' + prepared_snapshot)


def cmd_down(root):
    ensure_outside_repo(root)
    if not root.exists():
        print('devnet is not present')
        return
    check_marker(root)
    stop_recorded(root)
    removed = cleanup_snapshot(root)
    print('devnet stopped')
    if removed:
        print('snapshot removed')


def cmd_reset(root):
    ensure_outside_repo(root)
    if not root.exists():
        print('datadir already absent')
        return
    check_marker(root)
    stop_recorded(root)
    cleanup_snapshot(root)
    shutil.rmtree(root)
    print('datadir removed')


def cmd_snapshot(root, path):
    """Point the running producer at PATH and write one snapshot now."""
    ensure_outside_repo(root)
    prepared = prepare_snapshot_path(path)
    state = load_state(root)
    control = state.get('control')
    producer = state.get('producer_pid')
    if not control or not producer or not owned(producer, root):
        raise SnapshotError('block producer is not running')
    reply = control_call(control['host'], control['port'], {
        'token': state['token'], 'cmd': 'snapshot', 'path': str(prepared),
    }, timeout=120)
    if not reply.get('ok'):
        message = reply.get('error') if isinstance(reply.get('error'), str) else ''
        if not message or '127.0.0.1' in message or '\n' in message:
            message = 'snapshot path refused'
        raise SnapshotError(message)
    print('snapshot: ' + str(prepared))


def cmd_status(root):
    ensure_outside_repo(root)
    print(json.dumps(status_document(root), indent=2))


def cmd_demo(root):
    ensure_outside_repo(root)
    state = load_state(root)
    wallet = next(node for node in state['nodes'] if node['role'] == 'relay')
    rpc = rpc_for(wallet)
    control = state.get('control')
    if not control:
        raise DevnetError('block producer is not running')
    started = time.monotonic()
    rpc.call('createwallet', named={'wallet_name': 'payer', 'descriptors': True, 'load_on_startup': True})
    rpc.call('createwallet', named={'wallet_name': 'payee', 'descriptors': True, 'load_on_startup': True})
    payer = rpc.call('getnewaddress', wallet='payer')
    payee = rpc.call('getnewaddress', wallet='payee')
    if not (str(payer).startswith('rpq1r') and str(payee).startswith('rpq1r')):
        raise DevnetError('expected unblinded pqh addresses')
    info = rpc.call('getaddressinfo', payer, wallet='payer')
    script = info['scriptPubKey']
    if not isinstance(script, str):
        raise DevnetError('address info did not return a script')
    reply = control_call(control['host'], control['port'], {
        'token': state['token'], 'cmd': 'mine',
        'count': COINBASE_MATURITY + 1, 'script': script}, timeout=540)
    if not reply.get('ok'):
        raise DevnetError('funding blocks failed: ' + str(reply.get('error')))

    def funded():
        balance = rpc.call('getbalance', wallet='payer')
        return isinstance(balance, dict) and balance.get('bitcoin') == Decimal(50)

    wait_until(funded, 'payer coinbase maturity', 60)
    fund_seconds = time.monotonic() - started
    sent_at = time.monotonic()
    txid = rpc.call('sendtoaddress', named={'address': payee, 'amount': 1, 'fee_rate': 2}, wallet='payer')
    send_seconds = time.monotonic() - sent_at
    certified_at = time.monotonic()
    reply = control_call(control['host'], control['port'], {
        'token': state['token'], 'cmd': 'mine', 'count': 1})
    if not reply.get('ok'):
        raise DevnetError('certifying block failed: ' + str(reply.get('error')))

    def confirmed():
        tx = rpc.call('gettransaction', txid, wallet='payee')
        return tx.get('confirmations', 0) >= 1

    wait_until(confirmed, 'payment certificate', 60)
    certify_seconds = time.monotonic() - certified_at
    recorded = rpc.call('gettransaction', named={'txid': txid, 'verbose': True}, wallet='payee')
    decoded = recorded.get('decoded') or rpc.call('decoderawtransaction', recorded['hex'])
    stacks = []
    for vin in decoded['vin']:
        witness = vin.get('txinwitness') or []
        lengths = [len(bytes.fromhex(item)) for item in witness]
        stacks.append(lengths)
        if lengths != [32, 1952, 64, 3309]:
            raise DevnetError('payment is not a dual-signed pqh spend: ' + str(lengths))
    print('txid: ' + txid)
    print('confirmations: ' + str(recorded.get('confirmations')))
    print('size: ' + str(decoded.get('size')))
    print('vsize: ' + str(decoded.get('vsize')))
    print('weight: ' + str(decoded.get('weight')))
    print('witness_stack: ' + json.dumps(stacks))
    print('fund_seconds: ' + format(fund_seconds, '.3f'))
    print('send_seconds: ' + format(send_seconds, '.3f'))
    print('certify_seconds: ' + format(certify_seconds, '.3f'))


class Producer:
    def __init__(self, root):
        self.root = root
        self.state = load_state(root)
        self.nodes = self.state['nodes']
        self.member = [rpc_for(node) for node in self.nodes if node['role'] == 'federation']
        self.wallet = rpc_for(next(node for node in self.nodes if node['role'] == 'relay'))
        self.lock = threading.Lock()
        self.stop = threading.Event()
        self.log_path = root / 'producer.log'
        self.interval = float(self.state['interval_seconds'])
        generation = self.state.get('generation')
        self.generation = generation if type(generation) is int and 0 <= generation <= 2**64 - 1 else None
        self.snapshot_id = 0
        self.peer_aliases = {}
        self.next_peer_alias = 1
        self.genesis = None
        self.snapshot_path = None
        recorded = self.state.get('snapshot')
        if recorded:
            try:
                self.snapshot_path = prepare_snapshot_path(recorded)
            except SnapshotError as exc:
                self.log(str(exc))

    def log(self, message):
        with open(self.log_path, 'a') as handle:
            handle.write(time.strftime('%H:%M:%S') + ' ' + message + '\n')

    def next_time(self):
        wall = int(time.time())
        chosen = {}

        def bump(state):
            previous = int(state.get('mock_time', wall))
            chosen['time'] = previous + 1 if wall <= previous else wall
            state['mock_time'] = chosen['time']

        self.state = locked_update(self.root, bump)
        self.member[0].call('setmocktime', chosen['time'])
        return chosen['time']

    def wait_for_wallet_transactions(self):
        """Let P2P deliver wallet mempool transactions to member0. Never submit them."""
        try:
            txids = list(self.wallet.call('getrawmempool'))
        except DevnetError as exc:
            raise DevnetError('wallet mempool read failed: ' + str(exc))
        if not txids:
            return
        deadline = time.monotonic() + RELAY_TIMEOUT
        missing = txids
        while time.monotonic() < deadline:
            if self.stop.is_set():
                raise DevnetError('stopped during P2P relay')
            try:
                have = set(self.member[0].call('getrawmempool'))
            except DevnetError as exc:
                self.log('member0 mempool: ' + str(exc))
                time.sleep(0.2)
                continue
            missing = [txid for txid in txids if txid not in have]
            if not missing:
                for txid in txids:
                    self.log('P2P member0 has wallet tx ' + txid)
                return
            time.sleep(0.2)
        still = self._unconfirmed(missing)
        if not still:
            for txid in missing:
                self.log('P2P member0 already certified wallet tx ' + txid)
            return
        raise DevnetError('P2P relay failed: member0 did not receive wallet transaction(s) ' + ', '.join(still))

    def _unconfirmed(self, txids):
        rpc = self.member[0]
        found = set()
        height = rpc.call('getblockcount')
        for delta in range(min(8, height + 1)):
            block = rpc.call('getblock', rpc.call('getblockhash', height - delta), 1)
            found.update(block_txids(block))
        return [txid for txid in txids if txid not in found]

    def wait_for_wallet_block(self, blockhash):
        deadline = time.monotonic() + RELAY_TIMEOUT
        last = None
        while time.monotonic() < deadline:
            if self.stop.is_set():
                raise DevnetError('stopped during P2P relay')
            try:
                if self.wallet.call('getbestblockhash') == blockhash:
                    self.log('P2P wallet has block ' + blockhash)
                    return
            except DevnetError as exc:
                last = str(exc)
            time.sleep(0.2)
        detail = '' if last is None else ': ' + last
        raise DevnetError('P2P relay failed: wallet did not receive block ' + blockhash + detail)

    def produce(self, script):
        self.wait_for_wallet_transactions()
        self.next_time()
        named = {'coinbase_script': script} if script else None
        block = self.member[0].call('getnewblockhex', named=named)
        height = self.member[0].call('getblockcount') + 1
        excluded = height % MEMBERS
        shares = []
        for slot in range(MEMBERS):
            if slot == excluded:
                continue
            shares.append(self.member[slot].call('signpqshare', block))
        signed = self.member[0].call('combinepqblock', block, shares)
        result = self.member[0].call('submitblock', signed)
        if result not in (None, 'duplicate'):
            raise DevnetError('submitblock member0: ' + str(result))
        best = self.member[0].call('getbestblockhash')
        for txid in block_txids(self.member[0].call('getblock', best, 1))[1:]:
            self.log('P2P block ' + best + ' includes ' + txid)
        self.wait_for_wallet_block(best)
        self.log('height ' + str(height) + ' hash ' + best + ' signers ' +
                 ','.join(str(share['slot']) for share in shares))
        return best

    def handle(self, request):
        if request.get('token') != self.state['token']:
            return {'ok': False, 'error': 'bad token'}
        command = request.get('cmd')
        if command == 'ping':
            return {'ok': True, 'height': self.member[0].call('getblockcount')}
        if command == 'stop':
            self.stop.set()
            return {'ok': True}
        if command == 'snapshot':
            return self.command_snapshot(request.get('path'))
        if command != 'mine':
            return {'ok': False, 'error': 'unknown command'}
        count = int(request.get('count', 0))
        if count < 1 or count > 500:
            return {'ok': False, 'error': 'count out of range'}
        script = request.get('script') or None
        hashes = []
        with self.lock:
            for index in range(count):
                if self.stop.is_set():
                    return {'ok': False, 'error': 'stopped', 'hashes': hashes}
                hashes.append(self.produce(script if index == 0 else None))
            self.write_snapshot()
        return {'ok': True, 'height': self.member[0].call('getblockcount'), 'hashes': hashes}

    def serve(self, sock):
        sock.listen(4)
        sock.settimeout(0.5)
        while not self.stop.is_set():
            try:
                conn, _ = sock.accept()
            except socket.timeout:
                continue
            with conn:
                conn.settimeout(600)
                data = b''
                try:
                    while b'\n' not in data and len(data) < 200000:
                        chunk = conn.recv(65536)
                        if not chunk:
                            break
                        data += chunk
                    request = json.loads(data.split(b'\n', 1)[0].decode())
                    reply = self.handle(request)
                except Exception as exc:
                    reply = {'ok': False, 'error': str(exc)}
                    self.log('control: ' + str(exc))
                conn.sendall((json.dumps(reply) + '\n').encode())

    def run(self):
        signal.signal(signal.SIGTERM, lambda *_: self.stop.set())
        signal.signal(signal.SIGINT, lambda *_: self.stop.set())
        sock = socket.socket()
        sock.bind(('127.0.0.1', 0))
        host, port = sock.getsockname()

        def publish(state):
            state['control'] = {'host': host, 'port': port}

        self.state = locked_update(self.root, publish)
        thread = threading.Thread(target=self.serve, args=(sock,), daemon=True)
        thread.start()
        self.log('control ' + host + ':' + str(port))
        while not self.stop.is_set():
            with self.lock:
                if self.stop.is_set():
                    break
                try:
                    self.produce(None)
                except Exception as exc:
                    self.log('block failed: ' + str(exc))
                self.write_snapshot()
            self.stop.wait(self.interval)
        sock.close()

    def peer_alias(self, peer):
        identity = peer.get('pq_identity')
        if type(identity) is str and is_hex64(identity.lower()):
            key = identity.lower()
        else:
            node_id = peer.get('id')
            if type(node_id) is not int:
                return None
            key = 'id:' + str(node_id)
        alias = self.peer_aliases.get(key)
        if alias is None:
            alias = 'peer-' + str(self.next_peer_alias)
            self.next_peer_alias += 1
            self.peer_aliases[key] = alias
        return alias

    def publishable_peer(self, peer):
        inbound = peer.get('inbound')
        if inbound is True:
            direction = 'inbound'
        elif inbound is False:
            direction = 'outbound'
        else:
            return None
        transport = peer.get('transport_protocol_type')
        if transport not in ('xwing-v1', 'v1'):
            return None
        pq = peer.get('pq')
        if type(pq) is not bool:
            return None
        auth = peer.get('pq_auth')
        if auth not in ('verified', 'none'):
            return None
        height = None
        for key in ('synced_headers', 'startingheight'):
            candidate = peer.get(key)
            if type(candidate) is int and 0 <= candidate <= 2**64 - 1:
                height = candidate
                break
        alias = self.peer_alias(peer)
        if alias is None:
            return None
        return {
            'alias': alias,
            'direction': direction,
            'transport': transport,
            'pq': pq,
            'pq_auth': auth,
            'height': height,
        }

    def signer_slots(self, block):
        try:
            found = certificate(block)
        except (TypeError, ValueError):
            return []
        if not found:
            return []
        slots = []
        for slot in found:
            if type(slot) is not int or not 0 <= slot <= 255:
                raise SnapshotError('snapshot unavailable')
            slots.append(slot)
        return slots

    def recent_blocks(self, tip_hash):
        # getblock verbosity 1 includes txids. Only height, hash, time, count,
        # size, and the certificate bitmap are copied out.
        blocks = []
        current = tip_hash
        seen = set()
        previous_height = None
        while current and current not in seen and len(blocks) < OBSERVER_BLOCKS:
            seen.add(current)
            block = self.wallet.call('getblock', current, 1)
            if not isinstance(block, dict):
                raise SnapshotError('snapshot unavailable')
            digest = block.get('hash')
            if type(digest) is not str or not is_hex64(digest.lower()):
                raise SnapshotError('snapshot unavailable')
            height = as_u64(block.get('height'))
            if previous_height is not None and height != previous_height - 1:
                break
            entry = {
                'height': height,
                'hash': digest.lower(),
                'time': as_i64(block.get('time')),
                'tx_count': as_u32(block.get('nTx')),
                'size': as_u32(block.get('size')),
                'signers': self.signer_slots(block),
            }
            blocks.append(entry)
            if height == 0:
                break
            previous_height = height
            parent = block.get('previousblockhash')
            current = parent.lower() if type(parent) is str else None
        return blocks

    def genesis_hash(self):
        if self.genesis is None:
            value = self.wallet.call('getblockhash', 0)
            if type(value) is not str or not is_hex64(value.lower()):
                raise SnapshotError('snapshot unavailable')
            self.genesis = value.lower()
        return self.genesis

    def member_rows(self):
        rows = []
        for slot in range(MEMBERS):
            reachable = False
            if slot < len(self.member):
                try:
                    height = self.member[slot].call('getblockcount', timeout=5)
                    reachable = type(height) is int and height >= 0
                except (DevnetError, OSError):
                    reachable = False
            rows.append({'slot': slot, 'alias': 'member-' + str(slot), 'reachable': reachable})
        return rows

    def observer_document(self, snapshot_id):
        if self.generation is None:
            raise SnapshotError('snapshot unavailable')
        info = self.wallet.call('getblockchaininfo')
        if not isinstance(info, dict) or info.get('chain') != CHAIN:
            raise SnapshotError('snapshot unavailable')
        tip = info.get('bestblockhash')
        if type(tip) is not str or not is_hex64(tip.lower()):
            raise SnapshotError('snapshot unavailable')
        initial = info.get('initialblockdownload')
        if type(initial) is not bool:
            raise SnapshotError('snapshot unavailable')
        blocks = self.recent_blocks(tip.lower())
        if not blocks or blocks[0]['hash'] != tip.lower():
            raise SnapshotError('snapshot unavailable')
        peers = self.wallet.call('getpeerinfo')
        if not isinstance(peers, list):
            raise SnapshotError('snapshot unavailable')
        rows = []
        for peer in peers:
            if isinstance(peer, dict):
                row = self.publishable_peer(peer)
                if row is not None:
                    rows.append(row)
        rows.sort(key=lambda row: int(row['alias'].split('-', 1)[1]))
        pool = self.wallet.call('getmempoolinfo')
        raw = self.wallet.call('getrawmempool')
        if not isinstance(pool, dict) or not isinstance(raw, list):
            raise SnapshotError('snapshot unavailable')
        enabled = self.state.get('peg_enabled', PEG_ENABLED)
        if enabled is True:
            peg = {'enabled': True, 'parent': 'bitcoin-regtest'}
        elif enabled is False:
            peg = {'enabled': False, 'parent': None}
        else:
            raise SnapshotError('snapshot unavailable')
        return {
            'schema': OBSERVER_SCHEMA,
            'chain': CHAIN,
            'lab': True,
            'value': 'none',
            'genesis': self.genesis_hash(),
            'generation': as_u64(self.generation),
            'snapshot_id': as_u64(snapshot_id),
            'written_at': as_i64(int(time.time())),
            'sync': {
                'height': as_u64(info.get('blocks')),
                'best_hash': tip.lower(),
                'headers': as_u64(info.get('headers')),
                'initial_download': initial,
            },
            'network': {
                'peers': rows[:OBSERVER_PEERS],
                'counts': {
                    'total': as_u32(len(rows)),
                    'pq': as_u32(sum(1 for row in rows if row['pq'])),
                    'pq_verified': as_u32(sum(1 for row in rows if row['pq'] and row['pq_auth'] == 'verified')),
                },
            },
            'policy': {
                'connections': 'xwing-v1',
                'block_signing': 'hybrid-3-of-4',
                'spend_signatures': 'hybrid-v3',
            },
            'blocks': blocks,
            'mempool': {
                'count': as_u32(pool.get('size')),
                'vbytes': as_u64(pool.get('bytes')),
            },
            'federation': {
                'threshold': 3,
                'size': 4,
                'members': self.member_rows(),
                'last_signers': list(blocks[0]['signers']),
            },
            'peg': peg,
        }

    def write_snapshot(self):
        if self.snapshot_path is None or self.generation is None:
            return False
        try:
            self.snapshot_path = prepare_snapshot_path(self.snapshot_path)
            payload = encode_observer(self.observer_document(self.snapshot_id + 1))
            atomic_write_snapshot(self.snapshot_path, payload)
        except SnapshotError as exc:
            self.log(str(exc))
            return False
        except Exception as exc:
            self.log('snapshot skipped: ' + exc.__class__.__name__)
            return False
        self.snapshot_id += 1
        self.log('snapshot ' + str(self.snapshot_id))
        return True

    def command_snapshot(self, raw_path):
        try:
            path = prepare_snapshot_path(raw_path or '')
        except SnapshotError as exc:
            return {'ok': False, 'error': str(exc)}
        with self.lock:
            previous = self.snapshot_path
            self.snapshot_path = path
            if not self.write_snapshot():
                self.snapshot_path = previous
                return {'ok': False, 'error': 'snapshot unavailable'}
            current = self.snapshot_path

            def remember(state):
                state['snapshot'] = str(current)

            self.state = locked_update(self.root, remember)
            if previous is not None and previous != current:
                remove_snapshot_file(previous)
        return {'ok': True, 'snapshot_id': self.snapshot_id}


def parse_args(argv):
    parser = argparse.ArgumentParser(description='Local reliquiae-pqtest devnet')
    parser.add_argument('command', choices=('up', 'down', 'status', 'demo', 'reset', 'snapshot', '_produce'))
    parser.add_argument('snapshot_path', nargs='?', type=Path, help='Output path for the snapshot command')
    parser.add_argument('--datadir-root', type=Path, help='Runtime directory. Default: $TMPDIR/reliquiae-pqtest-devnet')
    parser.add_argument('--bin-dir', type=Path, help='Directory containing reliquiaed. Default: <repo>/.tmp/build/src')
    parser.add_argument('--interval', type=float, default=10, help='Seconds between blocks (default: 10)')
    parser.add_argument('--snapshot', type=Path, help='Write an observer snapshot here while the devnet is up')
    args = parser.parse_args(argv)
    if args.interval <= 0:
        parser.error('--interval must be positive')
    if args.command == 'snapshot' and args.snapshot_path is None:
        parser.error('usage: devnet.py snapshot PATH')
    if args.snapshot_path is not None and args.command != 'snapshot':
        parser.error('PATH is only valid with the snapshot command')
    if args.snapshot is not None and args.command != 'up':
        parser.error('--snapshot is only valid with up')
    root = resolve_dir(args.datadir_root or default_datadir())
    bindir = resolve_dir(args.bin_dir or (repo_root() / '.tmp' / 'build' / 'src'))
    return args, root, bindir


def main(argv):
    args, root, bindir = parse_args(argv)
    try:
        if args.command == 'up':
            cmd_up(root, bindir, args.interval, args.snapshot)
        elif args.command == 'down':
            cmd_down(root)
        elif args.command == 'status':
            cmd_status(root)
        elif args.command == 'demo':
            cmd_demo(root)
        elif args.command == 'reset':
            cmd_reset(root)
        elif args.command == 'snapshot':
            cmd_snapshot(root, args.snapshot_path)
        elif args.command == '_produce':
            Producer(root).run()
    except DevnetError as exc:
        print('devnet: ' + str(exc), file=sys.stderr)
        return 1
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
