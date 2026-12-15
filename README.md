<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="src/qt/res/icons/reliquiae-wordmark.png">
    <img src="src/qt/res/icons/reliquiae-wordmark-light.png" alt="Reliquiae" width="360">
  </picture>
</p>

# Reliquiae

Reliquiae is a Bitcoin sidechain for communities that may be cut off from the
internet. It is built on [Elements](https://github.com/ElementsProject/elements)
and Bitcoin Core, and its test network uses hybrid signatures that combine
classical and post-quantum cryptography.

**Test network only. Coins on it have no real value.** Website:
[reliquiae.org](https://reliquiae.org).

<p align="center"><img src="doc/images/reliquiae-peg.png" alt="Bitcoin and Reliquiae chains side by side, linked by peg-in and peg-out" width="560"></p>

## What is in this branch

- **Hybrid spends.** Outputs on the `reliquiae-pqtest` chain need both a
  Schnorr signature and an ML-DSA-65 signature. Nodes reject a spend if either
  is missing or invalid.
- **Federation-signed blocks.** Three of four federation members sign each
  block with both algorithms. The federation keys are public test keys, so
  anyone can sign a competing history.
- **Hybrid peer connections.** Nodes agree a shared secret with X-Wing
  (X25519 + ML-KEM-768) and can authenticate peers with hybrid signatures.
- **Test peg.** Peg-in and peg-out against a Bitcoin regtest. Bitcoin-side
  custody is a classical 3-of-4 multisig: Bitcoin checks ECDSA only. A burn
  does not guarantee a payout.
- **Reliquiae-Qt.** A desktop wallet and node with overview, send, receive,
  transaction history, federation status and the peg screens.

Post-quantum code uses the published `mldsa-native` and `mlkem-native`
libraries and Monocypher for X25519. **No part of Reliquiae has been
independently audited.** Carrying Reliquiae over the RemnantLink radio mesh is
designed and in testing, not yet verified over the air.

<p align="center">
<img src="doc/images/reliquiae-qt-overview-light.png" alt="Reliquiae-Qt overview screen" width="49%">
<img src="doc/images/reliquiae-qt-node-federation-dark.png" alt="Reliquiae-Qt federation status screen" width="49%">
</p>

## Build

Follow the [macOS](doc/build-osx.md), [Unix](doc/build-unix.md) or
[Windows](doc/build-windows.md) guide, then:

```sh
./autogen.sh
./configure --with-gui=qt5
make -j"$(nproc 2>/dev/null || sysctl -n hw.ncpu)"
```

Run the wallet with `src/qt/reliquiae-qt` or the node with `src/reliquiaed`.
Both default to `reliquiae-pqtest`. Use `src/reliquiae-cli` for RPC.
The daemon requires a Bitcoin regtest backend for peg validation. For an
isolated test without peg validation, run `src/reliquiaed -validatepegin=0`.
Use `-chain=` to select another network. Other tools include
`reliquiae-wallet`, `reliquiae-tx` and `reliquiae-util`.

The optional `reliquiae.conf` goes in `~/.reliquiae` on Linux,
`~/Library/Application Support/Reliquiae` on macOS, or
`%APPDATA%\Reliquiae` on Windows. The test network starts with a fresh
data directory. Existing Elements wallets, settings and data are not migrated.

A local four-member test network
is in [`contrib/pqtest-devnet`](contrib/pqtest-devnet). See
[development and verification](doc/reliquiae-development.md) for the security
backports and tested build.

## Licence

MIT, as Elements and Bitcoin Core. See [COPYING](COPYING). The upstream
Elements README follows.

---

Elements Project blockchain platform
====================================

[![Release](https://img.shields.io/github/v/release/ElementsProject/elements?label=latest%20release&link=https%3A%2F%2Fgithub.com%2FElementsProject%2Felements%2Freleases%2Flatest)](https://github.com/ElementsProject/elements/releases)

https://elementsproject.org

This is the integration and staging tree for the Elements blockchain platform,
a collection of feature experiments and extensions to the Bitcoin protocol.
This platform enables anyone to build their own businesses or networks
pegged to Bitcoin as a sidechain or run as a standalone blockchain with arbitrary asset tokens.

Modes
-----

Elements supports a few different pre-set chains for syncing. Note though some are intended for QA and debugging only:

* Liquid mode: `reliquiaed -chain=liquidv1` (syncs with Liquid network)
* Bitcoin mainnet mode: `reliquiaed -chain=main` (not intended to be run for commerce)
* Bitcoin testnet mode: `reliquiaed -chain=test`
* Bitcoin regtest mode: `reliquiaed -chain=regtest`
* Elements custom chains: Any other `-chain=` argument. It has regtest-like default parameters that can be over-ridden by the user by a rich set of start-up options.

Confidential Assets
----------------
The latest feature in the Elements blockchain platform is Confidential Assets,
the ability to issue multiple assets on a blockchain where asset identifiers
and amounts are blinded yet auditable through the use of applied cryptography.

 * [Announcement of Confidential Assets](https://blockstream.com/2017/04/03/blockstream-releases-elements-confidential-assets.html)
 * [Confidential Assets Whitepaper](https://blockstream.com/bitcoin17-final41.pdf) to be presented [April 7th at Financial Cryptography 2017](http://fc17.ifca.ai/bitcoin/schedule.html) in Malta
 * [Confidential Assets Tutorial](contrib/assets_tutorial/assets_tutorial.py)
 * [Confidential Assets Demo](https://github.com/ElementsProject/confidential-assets-demo)
 * [Elements Code Tutorial](https://elementsproject.org/elements-code-tutorial/overview) covering blockchain configuration and how to use the main features.

Features of the Elements blockchain platform
----------------

Compared to Bitcoin itself, it adds the following features:
 * [Confidential Assets][asset-issuance]
 * [Confidential Transactions][confidential-transactions]
 * [Federated Two-Way Peg][federated-peg]
 * [Signed Blocks][signed-blocks]
 * [Additional opcodes][opcodes]

Previous elements that have been integrated into Bitcoin:
 * Segregated Witness
 * Relative Lock Time

Elements deferred for additional research and standardization:
 * [Schnorr Signatures][schnorr-signatures]

Additional RPC commands and parameters:
* [RPC Docs](https://elementsproject.org/en/doc/)

The CI (Continuous Integration) systems make sure that every pull request is built for Windows, Linux, and macOS,
and that unit/sanity tests are run automatically.

License
-------
Elements is released under the terms of the MIT license. See [COPYING](COPYING) for more
information or see http://opensource.org/licenses/MIT.

[confidential-transactions]: https://elementsproject.org/features/confidential-transactions
[opcodes]: https://elementsproject.org/features/opcodes
[federated-peg]: https://elementsproject.org/features#federatedpeg
[signed-blocks]: https://elementsproject.org/features#signedblocks
[asset-issuance]: https://elementsproject.org/features/issued-assets
[schnorr-signatures]: https://elementsproject.org/features/schnorr-signatures

What is the Elements Project?
-----------------
Elements is an open source, sidechain-capable blockchain platform. It also allows experiments to more rapidly bring technical innovation to the Bitcoin ecosystem.

Learn more on the [Elements Project website](https://elementsproject.org)

https://github.com/ElementsProject/elementsproject.github.io

Secure Reporting
------------------
See [our vulnerability reporting guide](SECURITY.md)

