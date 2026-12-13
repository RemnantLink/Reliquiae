#!/usr/bin/env python3
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""Capture the eight Qt pages on a disposable pqtest devnet (macOS)."""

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
OUTPUT = ROOT / 'doc/reliquiae-qt/phase1'
PAGES = ('overview', 'send', 'receive', 'transactions', 'node-information',
         'node-console', 'node-traffic', 'node-peers')


def capture(run, peer, theme, compact):
    size = (1024, 700) if compact else (1280, 800)
    work = run / (theme + ('-compact' if compact else ''))
    shots = work / 'shots'
    shots.mkdir(parents=True)
    data = work / 'node'
    wallet = data / devnet.CHAIN / 'wallets/Lab wallet'
    wallet.mkdir(parents=True)
    shutil.copyfile(run / 'payer.dat', wallet / 'wallet.dat')
    env = dict(os.environ, TMPDIR=str(work), QT_QPA_PLATFORM='offscreen',
               RELIQUIAE_QT_SCREENSHOT_DIR=str(shots), RELIQUIAE_QT_THEME=theme)
    env.pop('RELIQUIAE_QT_COMPACT', None)
    if compact:
        env['RELIQUIAE_QT_COMPACT'] = '1'
    args = [BIN / 'qt/elements-qt', '-chain=' + devnet.CHAIN, f'-datadir={data}',
            '-wallet=Lab wallet', '-connect=' + peer, '-listen=0', '-listenonion=0',
            '-dnsseed=0', '-fixedseeds=0', '-discover=0', '-splash=0',
            '-validatepegin=0', '-fallbackfee=0.0002', '-printtoconsole=1']
    with (work / 'qt.log').open('w') as log:
        subprocess.run(args, env=env, stdout=log, stderr=subprocess.STDOUT, check=True, timeout=90)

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
    run = Path(tempfile.mkdtemp(dir=ROOT / '.tmp', prefix='qt-'))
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
        devnet.rpc_for(relay).call('backupwallet', str(run / 'payer.dat'), wallet='payer')
        with ThreadPoolExecutor(max_workers=4) as pool:
            jobs = [pool.submit(capture, run, relay['listen'], theme, compact)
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
