# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""Shared offscreen Qt capture matrix and post-exit checks (macOS)."""

import argparse
import os
from pathlib import Path
import shutil
import struct
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
BIN = ROOT / '.tmp/build-qt/src'
OUTPUT = ROOT / '.tmp/phase6'


def start(description):
    parser = argparse.ArgumentParser(description=description, epilog=(
        'Requires a Qt build configured with --enable-qt-capture in .tmp/build-qt. '
        'Writes verified light and dark screenshots at both sizes and scales to .tmp/phase6.'))
    parser.parse_args()
    run = Path(tempfile.mkdtemp(dir='/tmp', prefix='rlq-qt-')).resolve()
    print(run, flush=True)
    (run / 'INCOMPLETE').touch()
    if '#define ENABLE_QT_CAPTURE 1' not in (BIN / 'config/bitcoin-config.h').read_text().splitlines():
        parser.error('Reconfigure with --enable-qt-capture and rebuild.')
    os.environ.update(TMPDIR=str(run), PYTHONDONTWRITEBYTECODE='1')
    return run


def variants(run):
    for scale in (1, 2):
        for compact in (False, True):
            for theme in ('light', 'dark'):
                yield Capture(run, theme, compact, scale)


class Capture:
    def __init__(self, run, theme, compact, scale):
        self.theme = theme
        self.compact = compact
        self.scale = scale
        self.output = OUTPUT / ('2x' if scale == 2 else '') / ('compact' if compact else '')
        self.work = run / self.output.relative_to(OUTPUT) / theme
        self.shots = self.work / 'shots'
        self.preferences = self.shots / 'reliquiae.org/Reliquiae.ini'
        self.preferences.parent.mkdir(parents=True)
        self.preferences.write_text(f'[General]\nappearance={theme}\nUseEmbeddedMonospacedFont=false\n')

    def launch(self, args, pages, **fixture):
        env = {k: v for k, v in os.environ.items() if not k.startswith('RELIQUIAE_QT_')}
        env.update(TMPDIR=str(self.work), QT_QPA_PLATFORM='offscreen', QT_SCALE_FACTOR=str(self.scale),
                   RELIQUIAE_QT_SCREENSHOT_DIR=str(self.shots), **fixture)
        if self.compact:
            env['RELIQUIAE_QT_COMPACT'] = '1'
        splash = '-splash=1' if 'splash' in pages else '-splash=0'
        with (self.work / 'qt.log').open('w') as log:
            subprocess.run([BIN / 'qt/reliquiae-qt', splash, *args], env=env, stdout=log,
                           stderr=subprocess.STDOUT, check=True, timeout=90)

        # The shot directory was created exclusively for this invocation.
        size = (1024, 700) if self.compact else (1280, 800)
        expected = tuple(n * self.scale for n in size)
        verified = []
        for page in pages:
            source = self.shots / (page + '.png')
            with source.open('rb') as stream:
                header = stream.read(24)
            if header[:8] != b'\x89PNG\r\n\x1a\n' or struct.unpack('>II', header[16:]) != expected:
                raise RuntimeError(f'Unexpected image or dimensions in {source}, expected {expected}')
            subprocess.run(['sips', '-s', 'format', 'bmp', source, '--out', self.work / 'decode.bmp'],
                           check=True, stdout=subprocess.DEVNULL)
            verified.append((source, self.output / f'{page}-{self.theme}.png'))
        return verified


def publish(run, files):
    for source, target in files:
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(source, target)
        print(target.relative_to(ROOT))
    (run / 'INCOMPLETE').rename(run / 'COMPLETE')
