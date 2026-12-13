# Distributed under the MIT software license, see the accompanying file COPYING.
"""One-shot regtest watchman. Public test keys only. Never fund with real BTC."""
import argparse
import hmac
from decimal import Decimal
from hashlib import sha256
from pathlib import Path

from test_framework.address import byte_to_base58
from test_framework.authproxy import AuthServiceProxy
from test_framework.key import ECKey, SECP256K1_ORDER
from test_framework.pq_block import GENESIS
from test_framework.segwit_addr import encode_segwit_address

REGTEST = '0f9188f13cb7b2c71f2a335e3a4fc328bf5beb436012afca590b1a11466e2206'
ASSET = '7e5e3871e692083e097192d2f4fc58ba9b21061ad75a6f388412d3a846e64452'
FEE = Decimal('0.00001000')


def require(condition, reason):
    if not condition:
        raise ValueError(reason)


def multisig(claim=None):
    """Elements pay-to-contract uses the compressed point, including its parity."""
    keys = []
    script = b'\x53'
    for scalar in range(101, 105):
        key = ECKey()
        key.set(scalar.to_bytes(32, 'big'), True)
        if claim is not None:
            tweak = int.from_bytes(hmac.digest(key.get_pubkey().get_bytes(), claim, 'sha256'), 'big')
            require(tweak < SECP256K1_ORDER, 'invalid tweak')
            key.set(((scalar + tweak) % SECP256K1_ORDER).to_bytes(32, 'big'), True)
        script += b'\x21' + key.get_pubkey().get_bytes()
        keys.append(byte_to_base58(key.get_bytes() + b'\x01', 239))
    return script + b'\x54\xae', keys


def certified(side, txid):
    location = side.getrawtransaction(txid, True)
    require(location.get('confirmations', 0) > 0, 'request or ancestor is not certified')
    # getblock reads via ReadBlockFromDisk, which rechecks CheckProof with
    # the fixed C2a roster even for known IDs. Use the actual block's tx.
    block = side.getblock(location['blockhash'], 2)
    require(block['height'] > 0 and block['confirmations'] > 0 and
            side.getblockhash(block['height']) == location['blockhash'], 'inactive block')
    certificate = block.get('signblock_witness_hex')
    require(isinstance(certificate, list) and len(certificate) == 7 and
            certificate[0] in ('07', '0b', '0d', '0e') and
            [len(bytes.fromhex(x)) for x in certificate[1:]] == [64, 3309] * 3, 'missing hybrid certificate')
    matches = [tx for tx in block['tx'][1:] if tx['txid'] == txid]
    require(len(matches) == 1, 'missing or coinbase transaction')
    return matches[0]


def trace_deposit(side, tx):
    # The C1 faucet uses the same asset. Support only an unbroken, single
    # input path from a real deposit, never coinbase, issuance or mixtures.
    for _ in range(64):
        require(len(tx['vin']) == 1, 'expected one input')
        vin = tx['vin'][0]
        require('issuance' not in vin and
                [len(bytes.fromhex(x)) for x in vin['txinwitness']] == [32, 1952, 64, 3309], 'expected pqh spend')
        if vin['is_pegin']:
            proof = [bytes.fromhex(x) for x in vin['pegin_witness']]
            require(len(proof) == 6 and proof[1][::-1].hex() == ASSET and proof[2][::-1].hex() == REGTEST and
                    proof[3][:2] == b'\x53\x20' and len(proof[3]) == 34, 'wrong deposit')
            return {'txid': vin['txid'], 'vout': vin['vout']}, proof[3], int.from_bytes(proof[0], 'little')
        tx = certified(side, vin['txid'])
        coin = tx['vout'][vin['vout']]
        script = bytes.fromhex(coin['scriptPubKey']['hex'])
        require(script[:2] == b'\x53\x20' and len(script) == 34 and coin.get('asset') == ASSET and
                coin.get('value', 0) > 0, 'expected explicit pqh coin')
    raise ValueError('deposit path too long')


def pay(side, btc, txid):
    """Derive all payout terms from the two trusted loopback full nodes."""
    require(btc.getblockchaininfo()['chain'] == 'regtest' and btc.getblockhash(0) == REGTEST, 'wrong Bitcoin network')
    require(side.getblockchaininfo()['chain'] == 'reliquiae-pqtest' and side.getblockhash(0) == GENESIS, 'wrong sidechain')
    base, _ = multisig()
    info = side.getsidechaininfo()
    require(info['pegged_asset'] == ASSET and info['parent_blockhash'] == REGTEST and
            info['current_fedpegscripts'] == [base.hex()], 'wrong peg policy')
    tip = side.getbestblockhash()
    request = certified(side, txid)
    burns = [v for v in request['vout'] if 'pegout_chain' in v['scriptPubKey']]
    require(len(burns) == 1 and burns[0].get('asset') == ASSET, 'expected one explicit burn')
    burn = burns[0]
    spk = burn['scriptPubKey']
    dest = bytes.fromhex(spk['pegout_hex'])
    require(spk['pegout_chain'] == REGTEST and
            ((len(dest) == 22 and dest[:2] == b'\x00\x14') or (len(dest) == 34 and dest[:2] == b'\x51\x20')) and
            spk['hex'] == '6a20' + bytes.fromhex(REGTEST)[::-1].hex() + bytes([len(dest)]).hex() + dest.hex(),
            'invalid Bitcoin destination')
    recipient = encode_segwit_address('bcrt', int(dest[0] == 0x51), dest[2:])
    outpoint, claim, sats = trace_deposit(side, request)
    script, keys = multisig(claim)
    coin = btc.gettxout(outpoint['txid'], outpoint['vout'], True)
    require(coin is not None and coin['confirmations'] >= (100 if coin['coinbase'] else 8), 'deposit spent or immature')
    require(coin['scriptPubKey']['hex'] == '0020' + sha256(script).hexdigest() and
            coin['value'] * 100000000 == sats, 'reserve mismatch')
    # Spend the original outpoint exactly once. Change uses the untweaked
    # reserve, never another claimable pay-to-contract output.
    change = encode_segwit_address('bcrt', 0, sha256(base).digest())
    amount = burn['value'] - FEE
    remainder = coin['value'] - burn['value']
    require(min(amount, remainder) >= FEE, 'payout or change too small')
    raw = btc.createrawtransaction([outpoint], [{recipient: amount}, {change: remainder}], 0, False)
    prev = dict(outpoint, amount=coin['value'], scriptPubKey=coin['scriptPubKey']['hex'], witnessScript=script.hex())
    require(side.getbestblockhash() == tip, 'sidechain tip changed')
    signed = btc.signrawtransactionwithkey(raw, keys[:3], [prev], 'ALL')
    require(signed['complete'], 'incomplete regtest signatures')
    require(side.getbestblockhash() == tip, 'sidechain tip changed during signing')
    return btc.sendrawtransaction(signed['hex'])


def local_rpc(cookie, port):
    credentials = cookie.read_text().strip()
    require(credentials.startswith('__cookie__:') and credentials.split(':', 1)[1].isalnum(), 'expected an RPC cookie')
    return AuthServiceProxy(f'http://{credentials}@127.0.0.1:{port}')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('txid')
    parser.add_argument('--side-cookie', type=Path, required=True)
    parser.add_argument('--bitcoin-cookie', type=Path, required=True)
    parser.add_argument('--side-port', type=int, default=19431)
    parser.add_argument('--bitcoin-port', type=int, default=18443)
    args = parser.parse_args()
    print(pay(local_rpc(args.side_cookie, args.side_port), local_rpc(args.bitcoin_cookie, args.bitcoin_port), args.txid))
