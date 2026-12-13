#!/usr/bin/env python3
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""Capture Qt wallet pages, dialogs and node tabs on a disposable pqtest devnet (macOS)."""

from concurrent.futures import ThreadPoolExecutor
import json
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile

sys.dont_write_bytecode = True
import devnet

ROOT = Path(__file__).resolve().parents[2]
BIN = ROOT / '.tmp/build-qt/src'
OUTPUT = ROOT / '.tmp/phase4'
PAGES = ('overview', 'send', 'send-confirm', 'receive', 'receive-address', 'transactions', 'transaction-detail',
         'intro', 'sync', 'options-main', 'options-wallet', 'options-network', 'options-display', 'encrypt',
         'node-information',
         'node-console', 'node-traffic', 'node-peers', 'node-federation')


def capture(run, peer, identity, payee, theme, compact):
    size = (1024, 700) if compact else (1280, 800)
    work = run / (theme + ('-compact' if compact else ''))
    shots = work / 'shots'
    shots.mkdir(parents=True)
    # Exercise the stored Display preferences in an isolated Qt profile.
    preferences = shots / 'bitcoin.org/Reliquiae.ini'
    preferences.parent.mkdir()
    preferences.write_text(f'[General]\nappearance={theme}\nUseEmbeddedMonospacedFont=false\n'
                           + ('pqrequireauth=true\n' if compact else ''))
    data = work / 'node'
    wallet = data / devnet.CHAIN / 'wallets/Lab wallet'
    wallet.mkdir(parents=True)
    shutil.copyfile(run / 'payer.dat', wallet / 'wallet.dat')
    env = dict(os.environ, TMPDIR=str(work), QT_QPA_PLATFORM='offscreen', RELIQUIAE_QT_PAYEE=payee,
               RELIQUIAE_QT_SCREENSHOT_DIR=str(shots))
    env.pop('RELIQUIAE_QT_THEME', None)
    env.pop('RELIQUIAE_QT_COMPACT', None)
    if compact:
        env['RELIQUIAE_QT_COMPACT'] = '1'
    args = [BIN / 'qt/elements-qt', '-chain=' + devnet.CHAIN, f'-datadir={data}',
            '-wallet=Lab wallet', '-connect=' + peer, '-listen=0', '-listenonion=0',
            '-dnsseed=0', '-fixedseeds=0', '-discover=0', '-splash=0',
            '-validatepegin=0', '-fallbackfee=0.0002', '-printtoconsole=1']
    # Exercise both trust policies on fresh sessions. The compact views
    # deliberately leave this non-member relay unpinned.
    if compact:
        # The relay is unpinned, so a saved requirement would prevent sync.
        # The override must win without overwriting the next launch's preference.
        args.append('-pqrequireauth=0')
    else:
        args.append('-pqpeer=' + identity)
    with (work / 'qt.log').open('w') as log:
        subprocess.run(args, env=env, stdout=log, stderr=subprocess.STDOUT, check=True, timeout=90)

    if compact and 'pqrequireauth=true' not in preferences.read_text().splitlines():
        raise RuntimeError('Startup override overwrote the GUI peer policy')

    # Decode after the owned process has exited. Publish only the original PNGs.
    verified = []
    destination = OUTPUT / 'compact' if compact else OUTPUT
    for page in PAGES:
        source = shots / (page + '.png')
        with source.open('rb') as stream:
            header = stream.read(24)
        if header[:8] != b'\x89PNG\r\n\x1a\n' or struct.unpack('>II', header[16:24]) != size:
            raise RuntimeError(f'Unexpected image or dimensions in {source}')
        subprocess.run(['sips', '-s', 'format', 'bmp', source, '--out', work / 'decode.bmp'],
                       check=True, stdout=subprocess.DEVNULL)
        verified.append((source, destination / f'{page}-{theme}.png'))
    return verified


def main():
    # Keep every process's data, settings, logs and images outside protected
    # folders. Expose the disposable run in the worktree via a unique link.
    run = Path(tempfile.mkdtemp(dir='/tmp', prefix='rlq-qt-')).resolve()
    OUTPUT.mkdir(parents=True, exist_ok=True)
    (ROOT / '.tmp' / run.name).symlink_to(run, target_is_directory=True)
    print(run, flush=True)
    marker = run / 'INCOMPLETE'
    marker.touch()
    os.environ.update(TMPDIR=str(run), PYTHONDONTWRITEBYTECODE='1')
    # The devnet requires its data outside its source tree. Stage an unchanged
    # standalone copy with the data in a sibling of that tree.
    launcher = run / 'source/contrib/pqtest-devnet/devnet.py'
    launcher.parent.mkdir(parents=True)
    shutil.copyfile(Path(devnet.__file__), launcher)
    data = run / 'devnet'

    def command(action):
        subprocess.run([sys.executable, launcher, action, '--bin-dir', BIN,
                        '--datadir-root', data], check=True)

    command('up')
    try:
        command('demo')
        nodes = json.loads((data / 'devnet.json').read_text())['nodes']
        relay = next(n for n in nodes if n['role'] == 'relay')
        rpc = devnet.rpc_for(relay)
        identity = rpc.call('getnetworkinfo')['pq_identity']
        payee = rpc.call('getnewaddress', wallet='payee')
        for tx in rpc.call('listtransactions', wallet='payer'):
            if tx.get('category') == 'send' and tx.get('address'):
                rpc.call('setlabel', tx['address'], 'Test node 02', wallet='payer')
            if tx.get('category') == 'generate' and tx.get('address'):
                rpc.call('setlabel', tx['address'], 'Devnet funding', wallet='payer')
        # Give the activity list real labelled incoming payments as well.
        payments = []
        for label in ('Test node 01', 'Lab transfer', 'Devnet faucet', 'Relay test', 'Wallet test', 'Lab funding'):
            dest = rpc.call('getnewaddress', label, wallet='payer')
            payments.append(rpc.call('sendtoaddress', wallet='payee',
                                     named={'address': dest, 'amount': 0.1, 'fee_rate': 2}))
        # A restored wallet knows the transactions before its node has their
        # mempool entries. Wait for a block so all four views start in sync.
        devnet.wait_until(lambda: all(rpc.call('gettransaction', txid, wallet='payer').get('confirmations', 0) > 0
                                      for txid in payments), 'incoming payment confirmations', 60)
        rpc.call('backupwallet', str(run / 'payer.dat'), wallet='payer')
        with ThreadPoolExecutor(max_workers=4) as pool:
            jobs = [pool.submit(capture, run, relay['listen'], identity, payee, theme, compact)
                    for theme in ('light', 'dark') for compact in (False, True)]
            files = [pair for job in jobs for pair in job.result()]
    finally:
        command('down')

    for source, target in files:
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(source, target)
        print(target.relative_to(ROOT))
    marker.rename(run / 'COMPLETE')


if __name__ == '__main__':
    main()
