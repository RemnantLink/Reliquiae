#!/usr/bin/env python3
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""Capture Qt wallet pages, dialogs and node tabs on a disposable pqtest devnet (macOS)."""

from concurrent.futures import ThreadPoolExecutor
import json
import shutil
import subprocess
import sys

sys.dont_write_bytecode = True
import devnet

from capture_common import BIN, publish, start, variants

PAGES = ('overview', 'send', 'send-confirm', 'receive', 'receive-address', 'transactions', 'transaction-detail',
         'intro', 'splash', 'about', 'sync', 'options-main', 'options-wallet', 'options-network', 'options-display', 'encrypt',
         'node-information',
         'node-console', 'node-traffic', 'node-peers', 'node-federation')


def capture(run, peer, identity, payee, view):
    if view.compact:
        with view.preferences.open('a') as prefs:
            prefs.write('pqrequireauth=true\n')
    data = view.work / 'node'
    wallet = data / devnet.CHAIN / 'wallets/Lab wallet'
    wallet.mkdir(parents=True)
    shutil.copyfile(run / 'payer.dat', wallet / 'wallet.dat')
    args = ['-chain=' + devnet.CHAIN, f'-datadir={data}',
            '-wallet=Lab wallet', '-connect=' + peer, '-listen=0', '-listenonion=0',
            '-dnsseed=0', '-fixedseeds=0', '-discover=0',
            '-validatepegin=0', '-fallbackfee=0.0002', '-printtoconsole=1']
    # Exercise both trust policies on fresh sessions. The compact views
    # deliberately leave this non-member relay unpinned.
    if view.compact:
        # The relay is unpinned, so a saved requirement would prevent sync.
        # The override must win without overwriting the next launch's preference.
        args.append('-pqrequireauth=0')
    else:
        args.append('-pqpeer=' + identity)
    verified = view.launch(args, PAGES, RELIQUIAE_QT_PAYEE=payee)
    if view.compact and 'pqrequireauth=true' not in view.preferences.read_text().splitlines():
        raise RuntimeError('Startup override overwrote the GUI peer policy')
    return verified


def main():
    run = start(__doc__)
    # The devnet requires its data outside its source tree. Stage an unchanged
    # standalone copy with the data in a sibling of that tree.
    launcher = run / 'source/contrib/pqtest-devnet/devnet.py'
    launcher.parent.mkdir(parents=True)
    shutil.copyfile(devnet.__file__, launcher)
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
            jobs = [pool.submit(capture, run, relay['listen'], identity, payee, view)
                    for view in variants(run)]
            files = [pair for job in jobs for pair in job.result()]
    finally:
        command('down')

    publish(run, files)


if __name__ == '__main__':
    main()
