#!/usr/bin/env python3
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""Preview C3 deposit proofs and a separate, unpaid burn on disposable local nodes."""

import configparser
from contextlib import contextmanager
from decimal import Decimal
import os
from pathlib import Path
import shutil
import socket
import struct
import subprocess
import sys
import tempfile
import time

sys.dont_write_bytecode = True
ROOT = Path(__file__).resolve().parents[2]
BIN = ROOT / '.tmp/build-qt/src'
sys.path.insert(0, str(ROOT / 'test/functional'))
from test_framework import util
from test_framework.authproxy import JSONRPCException
from test_framework.pq_block import TestFederation
from test_framework.pq_peg import local_rpc

CHAIN = 'reliquiae-pqtest'


def port():
    with socket.socket() as sock:
        sock.bind(('127.0.0.1', 0))
        return sock.getsockname()[1]


@contextmanager
def daemon(args, cookie, rpc_port, log):
    with log.open('w') as stream, subprocess.Popen(args, stdout=stream, stderr=subprocess.STDOUT) as process:
        try:
            deadline = time.monotonic() + 60
            while process.poll() is None and time.monotonic() < deadline:
                if cookie.exists():
                    try:
                        rpc = local_rpc(cookie, rpc_port)
                        rpc.getblockcount()
                        break
                    except (JSONRPCException, OSError):
                        pass
                time.sleep(0.1)
            else:
                raise RuntimeError(f'Node failed to start, see {log}')
            try:
                yield rpc
            finally:
                rpc._set_conn()  # Release the persistent HTTP connection before shutdown.
        finally:
            if process.poll() is None:
                process.terminate()
                try:
                    process.wait(timeout=45)
                except subprocess.TimeoutExpired:
                    process.kill()
                    raise


def prepare(node, btc):
    config = configparser.ConfigParser()
    config.read(BIN.parent / 'test/config.ini')
    util.node_fastmerkle = node
    fed = TestFederation(config)
    fed.generate(node, 1)
    node.createwallet(wallet_name='Lab wallet', descriptors=True)
    btc.createwallet('regtest')
    mine = btc.getnewaddress()
    btc.generatetoaddress(101, mine)

    def fund(pair, blocks):
        txid = btc.sendtoaddress(pair['mainchain_address'], 2)
        block = btc.generatetoaddress(blocks, mine)[0]
        return btc.gettransaction(txid)['hex'], btc.gettxoutproof([txid], block)

    initial = node.getpeginaddress()
    node.claimpegin(*fund(initial, 10), initial['claim_script'])
    fed.generate(node, 1)
    dest = btc.getnewaddress('', 'bech32')
    burn = node.sendtomainchain(dest, Decimal('0.5'))
    fed.generate(node, 1)
    if node.gettransaction(burn)['confirmations'] != 1:
        raise RuntimeError('Missing burn')
    pending = node.sendtomainchain(btc.getnewaddress('', 'bech32m'), Decimal('0.25'))
    if node.gettransaction(pending)['confirmations'] != 0:
        raise RuntimeError('Expected a pending burn')
    pair = node.getpeginaddress()
    tx, proof = fund(pair, 9)
    early, immature = fund(pair, 1)
    return dict(RELIQUIAE_QT_PENDING=pending, RELIQUIAE_QT_CERTIFIED=burn,
                RELIQUIAE_QT_PEG_SCRIPT=pair['claim_script'], RELIQUIAE_QT_TX=tx, RELIQUIAE_QT_PROOF=proof,
                RELIQUIAE_QT_EARLY_TX=early, RELIQUIAE_QT_EARLY_PROOF=immature, RELIQUIAE_QT_DESTINATION=dest)


def main():
    run = Path(tempfile.mkdtemp(dir='/tmp', prefix='rlq-peg-')).resolve()
    print(run, flush=True)
    marker = run / 'INCOMPLETE'
    marker.touch()
    (ROOT / '.tmp' / run.name).symlink_to(run, target_is_directory=True)
    os.environ.update(TMPDIR=str(run), PYTHONDONTWRITEBYTECODE='1')
    parent = run / 'bitcoin'
    data = run / 'node'
    parent.mkdir()
    data.mkdir()
    cookie = parent / 'regtest/.cookie'
    parent_port = port()
    local = ['-listen=0', '-connect=0', '-dnsseed=0', '-fixedseeds=0', '-discover=0', '-printtoconsole=1']
    bitcoin = [os.environ['PQ_BITCOIND'], '-regtest', f'-datadir={parent}', f'-rpcport={parent_port}',
               '-fallbackfee=0.00002', *local]
    files = []
    with daemon(bitcoin, cookie, parent_port, run / 'bitcoin.log') as btc:
        side_port = port()
        side = [f'-chain={CHAIN}', f'-datadir={data}', '-validatepegin=1', '-txindex=1', '-keypool=8',
                f'-mainchainrpcport={parent_port}', f'-mainchainrpccookiefile={cookie}', '-fallbackfee=0.0002', *local]
        with daemon([BIN / 'elementsd', f'-rpcport={side_port}', *side], data / CHAIN / '.cookie',
                    side_port, run / 'side.log') as node:
            fixture = prepare(node, btc)
        for theme in ('light', 'dark'):
            shots = run / theme
            prefs = shots / 'bitcoin.org/Reliquiae.ini'
            prefs.parent.mkdir(parents=True)
            prefs.write_text(f'[General]\nappearance={theme}\nUseEmbeddedMonospacedFont=false\n')
            env = dict(os.environ, QT_QPA_PLATFORM='offscreen', RELIQUIAE_QT_SCREENSHOT_DIR=str(shots), **fixture)
            for key in ('RELIQUIAE_QT_COMPACT', 'RELIQUIAE_QT_THEME', 'RELIQUIAE_QT_PAYEE'):
                env.pop(key, None)
            with (shots / 'qt.log').open('w') as log:
                subprocess.run([BIN / 'qt/elements-qt', '-splash=0', '-wallet=Lab wallet', *side], env=env,
                               stdout=log, stderr=subprocess.STDOUT, check=True, timeout=90)
            for name in ('deposit', 'deposit-immature', 'withdraw', 'withdraw-pending', 'withdraw-unpaid'):
                image = shots / f'{name}.png'
                header = image.read_bytes()[:24]
                if header[:8] != b'\x89PNG\r\n\x1a\n' or struct.unpack('>II', header[16:]) != (1280, 800):
                    raise RuntimeError(f'Bad capture {image}')
                subprocess.run(['sips', '-s', 'format', 'bmp', image, '--out', shots / 'check.bmp'],
                               check=True, stdout=subprocess.DEVNULL)
                files.append((image, f'{name}-{theme}.png'))

    output = ROOT / '.tmp/phase5'
    output.mkdir(exist_ok=True)
    for image, name in files:
        shutil.copyfile(image, output / name)
        print((output / name).relative_to(ROOT))
    marker.rename(run / 'COMPLETE')


if __name__ == '__main__':
    main()
