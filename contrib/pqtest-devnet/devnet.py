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
transaction never arrives on member0.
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


class DevnetError(RuntimeError):
    pass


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
    return 'elementsd' in command or 'devnet.py' in command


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
        '-fallbackfee=0.0002', '-minrelaytxfee=0.00001', '-validatepegin=0',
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


def cmd_up(root, bindir, interval):
    ensure_outside_repo(root)
    if root.exists():
        raise DevnetError('datadir already exists; run down and reset first: ' + str(root))
    elementsd = bindir / 'elementsd'
    if not elementsd.is_file() or not os.access(elementsd, os.X_OK):
        raise DevnetError('missing executable elementsd in ' + str(bindir))
    root.mkdir(mode=0o700)
    try:
        write_marker(root)
        state = {
            'interval_seconds': interval,
            'token': secrets.token_hex(16),
            'pids': [],
            'nodes': [],
            'mock_time': int(time.time()),
        }
        save_state(root, state)
        # The wallet has to be up first: its pq_identity is a -pqpeer pin on every member.
        wallet = start_node(elementsd, root, 'wallet', [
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
            node = start_node(elementsd, root, 'member' + str(slot), [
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
        raise
    print('devnet up: ' + str(root))
    print('members 0..3 on 127.0.0.1, wallet linked over P2P, block interval ' + str(interval) + 's')


def cmd_down(root):
    ensure_outside_repo(root)
    if not root.exists():
        print('devnet is not present')
        return
    check_marker(root)
    stop_recorded(root)
    print('devnet stopped')


def cmd_reset(root):
    ensure_outside_repo(root)
    if not root.exists():
        print('datadir already absent')
        return
    check_marker(root)
    stop_recorded(root)
    shutil.rmtree(root)
    print('datadir removed')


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
            self.stop.wait(self.interval)
        sock.close()


def parse_args(argv):
    parser = argparse.ArgumentParser(description='Local reliquiae-pqtest devnet')
    parser.add_argument('command', choices=('up', 'down', 'status', 'demo', 'reset', '_produce'))
    parser.add_argument('--datadir-root', type=Path, help='Runtime directory. Default: $TMPDIR/reliquiae-pqtest-devnet')
    parser.add_argument('--bin-dir', type=Path, help='Directory containing elementsd. Default: <repo>/.tmp/build/src')
    parser.add_argument('--interval', type=float, default=10, help='Seconds between blocks (default: 10)')
    args = parser.parse_args(argv)
    if args.interval <= 0:
        parser.error('--interval must be positive')
    root = resolve_dir(args.datadir_root or default_datadir())
    bindir = resolve_dir(args.bin_dir or (repo_root() / '.tmp' / 'build' / 'src'))
    return args, root, bindir


def main(argv):
    args, root, bindir = parse_args(argv)
    try:
        if args.command == 'up':
            cmd_up(root, bindir, args.interval)
        elif args.command == 'down':
            cmd_down(root)
        elif args.command == 'status':
            cmd_status(root)
        elif args.command == 'demo':
            cmd_demo(root)
        elif args.command == 'reset':
            cmd_reset(root)
        elif args.command == '_produce':
            Producer(root).run()
    except DevnetError as exc:
        print('devnet: ' + str(exc), file=sys.stderr)
        return 1
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
