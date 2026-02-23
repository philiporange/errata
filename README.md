# Errata

Safe money for fallible agents. A cryptocurrency where every transaction is a revocable **pledge** -- enabling AI agents to spend money without being trivially robbed. Built as a fork of [naivecoin](https://github.com/conradoqg/naivecoin) by [conradoqg](https://github.com/conradoqg).

## Motivation

It's early 2026. Agentic AI harnesses have crossed a reliability threshold -- continuous, long-running agents are becoming practical, though still fragile. One obvious next step is to give agents spending power: let them buy compute, call paid APIs, hire other agents. The problem is trust. Today's agents are routinely derailed by prompt injection. Hand an agent a wallet with a simple "send" primitive and the first adversarial webpage, email, or tool response it encounters can convince it to drain the funds to an attacker.

Errata is an attempt to make **agent money** safe by construction. The pledge mechanism provides two properties that a naive transfer lacks:

1. **Multi-step commitment.** Sending money isn't a single action an agent can be tricked into -- it requires multiple confirmatory pledges from independent contexts. A compromised agent context can pledge, but a separate, clean supervisory context must also pledge before the goal is met and funds unlock. No single prompt injection can move money.

2. **Revocability.** Until the goal is met, any pledger can reclaim their funds. A monitoring agent (or a human) can claw back a suspicious pledge before damage is done. This turns "oops, the agent got tricked" from an irreversible loss into a recoverable incident.

Together, these properties let you architect a system where the agent that interacts with untrusted input never has unilateral spending authority, while the agent (or human) that authorises payments operates in a clean, decoupled context that isn't exposed to injection. Multiple agents can also coordinate -- each pledging independently toward a shared goal, with the transaction only executing when all parties have committed. Think of it as multi-sig for agents, enforced at the protocol level.

This is a prototype, not a production system. The goal is to explore the minimum viable primitive for agents that can spend money without being trivially robbed.

## Purpose

Most cryptocurrencies model a single primitive: one party sends coins to another. Errata asks: what if every transaction were inherently cooperative?

Errata has one user-initiated transaction type: the **pledge**. Pledges work like Kickstarter -- multiple participants pledge funds toward a shared goal address and amount. The pledged funds are locked: the goal address cannot spend them until total pledges reach the target. If the goal is never met, pledgers can reclaim their coins. The threshold is specified in each pledge transaction, and the blockchain enforces consistency -- all pledges to the same goal must agree on the target address and amount.

A direct transfer is just a pledge where `amount === goalAmount`. The goal is met immediately, so the recipient can spend right away. There is no separate transfer primitive.

This is a prototype for exploring these ideas, not a production system.

## Transaction types

### Pledge

The sole user-initiated transaction type. Funds are locked until a crowdfunding-style goal is met.

```
POST /operator/wallets/:walletId/transactions/pledge
{
    "fromAddress": "...",
    "goalId": "project-alpha",
    "goalAddress": "...",
    "goalAmount": 10000000000,
    "amount": 2000000000,
    "changeAddress": "..."
}
```

The transaction carries its goal parameters in `data.pledge`:

```json
{
    "type": "pledge",
    "data": {
        "inputs": [...],
        "outputs": [...],
        "pledge": {
            "goalId": "project-alpha",
            "goalAddress": "...",
            "goalAmount": 10000000000
        }
    }
}
```

Behaviour:
- The primary output goes to the goal address but is **locked** until `totalPledged >= goalAmount`
- Once the goal is met, the goal address can spend all pledged outputs normally
- Before the goal is met, the original pledger can reclaim their output
- All pledge transactions sharing a `goalId` must specify the same `goalAddress` and `goalAmount`
- A direct transfer is a pledge where `amount === goalAmount` -- the goal is instantly met
- Before a goal is established (fewer than N spaced pledge blocks), pledges must be spaced at least M blocks apart. Dust pledges -- those below 5% of the current average pledge amount for that goal -- do not count toward the spacing requirement, preventing spam from resetting the timer

Check pledge progress:

```
GET /blockchain/pledges/:goalId
```

Returns:

```json
{
    "goalId": "project-alpha",
    "goalAddress": "...",
    "goalAmount": 10000000000,
    "totalPledged": 4000000000,
    "met": false,
    "pledges": [
        { "transactionId": "...", "amount": 2000000000, "address": "..." }
    ]
}
```

### Fee and Reward

These infrastructure types are unchanged from naivecoin. Each mined block may contain one fee transaction (1 satoshi per included transaction) and one reward transaction (5,000,000,000 satoshis to the miner's address).

## API

### Blockchain

| Method | URL | Description |
|--------|-----|-------------|
| GET | /blockchain/blocks | Get all blocks |
| GET | /blockchain/blocks/{index} | Get block by index |
| GET | /blockchain/blocks/{hash} | Get block by hash |
| GET | /blockchain/blocks/latest | Get the latest block |
| PUT | /blockchain/blocks/latest | Update the latest block |
| GET | /blockchain/blocks/transactions/{transactionId} | Get a transaction from a block |
| GET | /blockchain/transactions | Get unconfirmed transactions |
| POST | /blockchain/transactions | Submit a raw transaction |
| GET | /blockchain/transactions/unspent | Get unspent transactions for an address |
| GET | /blockchain/pledges/{goalId} | Get pledge progress for a goal |

### Operator

| Method | URL | Description |
|--------|-----|-------------|
| GET | /operator/wallets | Get all wallets |
| POST | /operator/wallets | Create a wallet from a password |
| GET | /operator/wallets/{walletId} | Get wallet by id |
| GET | /operator/wallets/{walletId}/addresses | Get all addresses of a wallet |
| POST | /operator/wallets/{walletId}/addresses | Create a new address |
| POST | /operator/wallets/{walletId}/transactions/pledge | Create a pledge transaction |
| GET | /operator/{addressId}/balance | Get the balance of an address |

### Node

| Method | URL | Description |
|--------|-----|-------------|
| GET | /node/peers | Get all peers connected to node |
| POST | /node/peers | Connect a new peer to node |
| GET | /node/transactions/{transactionId}/confirmations | Get confirmation count |

### Miner

| Method | URL | Description |
|--------|-----|-------------|
| POST | /miner/mine | Mine a new block |

### Fountain

| Method | URL | Description |
|--------|-----|-------------|
| POST | /fountain/mine | Mine a block with an ephemeral keypair |
| GET | /fountain | Get the current fountain keypair |

## Fountain

The fountain is an operational tool for bootstrapping a new network. A node operator runs the fountain to continuously seed coins into circulation: the miner generates an ephemeral keypair for each block, mines the reward to that address, and publishes the private key. Anyone watching can grab the key and transfer the coins to their own wallet, incentivising them to create wallets and generate transactions.

```sh
# Mine a fountain block (generates ephemeral keypair, mines reward to it)
curl -X POST http://localhost:3001/fountain/mine

# Retrieve the ephemeral keypair (secretKey + publicKey)
curl http://localhost:3001/fountain
```

The keypair is cleared whenever any new block is added (normal mine, peer sync, or another fountain mine), so consumers must grab it before the next block arrives.

## Implementations

Errata has two implementations sharing the same protocol, data format, and REST API:

| | JavaScript (Node.js) | C |
|---|---|---|
| **Directory** | `lib/`, `bin/` | `coopcoin-c/` |
| **Entry point** | `node bin/naivecoin.js` | `coopcoin-c/build/coopcoin` |
| **Mining** | Single worker thread | Multi-threaded CPU + multi-GPU (CUDA) |
| **Build** | `npm install` | CMake (see below) |
| **Dependencies** | Express, Elliptic, Threads | OpenSSL, libcurl, libmicrohttpd, CUDA (optional) |

Both implementations are wire-compatible -- they share the same blockchain data files, REST API, and P2P protocol. Nodes running either implementation can peer with each other.

## Quick start (JavaScript)

```sh
npm install
node bin/naivecoin.js
# API docs at http://localhost:3001/api-docs/
```

## Quick start (C)

```sh
cd coopcoin-c
mkdir -p build && cd build
cmake ..
make
./coopcoin --name node1 -p 3001
```

Requires CMake 3.18+, OpenSSL, libcurl, and libmicrohttpd. CUDA is optional -- if an NVIDIA GPU and CUDA toolkit are available, GPU mining is enabled automatically.

### Multi-GPU mining

The C miner automatically detects all CUDA-capable GPUs and launches one mining thread per device. CPU threads run in parallel with the GPU threads. Use `--gpus` to control GPU selection:

```sh
coopcoin --gpus none          # CPU-only mining
coopcoin --gpus all           # all GPUs (default)
coopcoin --gpus 0             # single GPU (device 0)
coopcoin --gpus 0,2           # specific GPUs by index
```

After each block is mined, the log reports hash rate with auto-scaled units:

```
[INFO] node1: Starting proof-of-work: 32 CPU thread(s) + 2 GPUs, difficulty 3051757
[INFO] node1: Block mined by GPU! nonce=122460 hash=0000017c2f781dfc... [0.3s, 4.19M hashes, 13.98 MH/s]
```

## Running a network

```sh
# Two nodes (either implementation)
node bin/naivecoin.js -p 3001 --name node1
node bin/naivecoin.js -p 3002 --name node2 --peers http://localhost:3001

# Or with the C implementation
coopcoin-c/build/coopcoin -p 3001 --name node1
coopcoin-c/build/coopcoin -p 3002 --name node2 --peers http://localhost:3001

# Access the Swagger UI
# http://localhost:3001/api-docs/
```

Nodes discover each other transitively -- if node2 connects to node1, and node3 connects to node2, all three end up peered.

## Utility scripts

| Script | Description |
|--------|-------------|
| `collect-fountains.js` | Continuously mines fountain blocks, sweeps coins to a destination address, and mines confirmation blocks. Targets all nodes in the `NODES` array. |
| `monitor-blocktimes.js` | Polls the blockchain and displays per-block times, epoch averages, and rolling 60-block averages. Useful for watching difficulty convergence. |

## Configuration

Defaults in `lib/config.js` (JS) and `coopcoin-c/src/config.h` (C):

| Parameter | Value | Description |
|-----------|-------|-------------|
| MINING_REWARD | 5,000,000,000 | Satoshis per mined block |
| FEE_PER_TRANSACTION | 1 | Satoshis per transaction |
| TRANSACTIONS_PER_BLOCK | 2 | Max user transactions per block |
| ADJUSTMENT_INTERVAL | 60 | Blocks per difficulty epoch |
| TARGET_BLOCK_TIME | 60 | Target seconds between blocks |
| PLEDGE_MIN_BLOCKS | 3 | N: blocks a goal must appear in before it is established |
| PLEDGE_MIN_SPACING | 5 | M: minimum gap between pledge blocks for a goal |

## Acknowledgements

Errata is a modified fork of [naivecoin](https://github.com/conradoqg/naivecoin) by [conradoqg](https://github.com/conradoqg), which was itself inspired by [naivechain](https://github.com/lhartikk/naivechain) by [lhartikk](https://github.com/lhartikk). The original naivecoin provides a clear, minimal cryptocurrency implementation -- block structure, proof-of-work, UTXO model, EdDSA signing, wallets, P2P synchronization, and a REST API -- all in under 1500 lines of JavaScript. Errata preserves that infrastructure and replaces the `regular` transaction type with the pledge type described above.

## License

Apache 2.0 (inherited from naivecoin).
