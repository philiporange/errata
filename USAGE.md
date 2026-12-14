# Errata Usage Guide

Errata is a cryptocurrency designed for AI agents, where every transaction is a revocable **pledge** -- a multi-step commitment toward a shared goal. Funds are locked until the goal amount is reached. A direct transfer is simply a pledge where `amount === goalAmount`, meaning the goal is instantly met.

Built as a fork of [naivecoin](https://github.com/conradoqg/naivecoin).

## Quick Start

### JavaScript (Node.js)

```bash
npm install
node bin/naivecoin.js
# API docs at http://localhost:3001/api-docs/
```

### C (with GPU mining)

```bash
cd errata-c
mkdir -p build && cd build
cmake ..
make
./errata --name node1 -p 3001
```

**Build requirements:** CMake 3.18+, OpenSSL, libcurl, libmicrohttpd, pthreads. CUDA toolkit is optional -- GPU mining is enabled automatically when available.

```bash
# Ubuntu/Debian
sudo apt install cmake libssl-dev libcurl4-openssl-dev libmicrohttpd-dev

# Build without GPU (if no CUDA)
cmake -DERRATA_ENABLE_CUDA=OFF ..
```

## CLI

Both implementations accept the same flags:

```
node bin/naivecoin.js [options]    # JavaScript
errata-c/build/errata [options]  # C
```

| Flag | Env Variable | Default | Description |
|------|-------------|---------|-------------|
| `-a, --host` | `HOST` | `localhost` | Bind address |
| `-p, --port` | `PORT` or `HTTP_PORT` | `3001` | HTTP port |
| `-l, --log-level` | `LOG_LEVEL` | `6` | 0=silent, 3=error, 4=warn, 6=info, 7=debug |
| `--peers` | `PEERS` | | Peer URLs (`PEERS` is comma-separated; `--peers` is space-separated in JS and comma-separated in C) |
| `--name` | `NAME` | `1` | Node identifier |
| `--gpus` | `GPUS` | `all` | GPU selection: `all`, `none`, or comma-separated device indices (e.g. `0,2`) (C only) |
| `-h, --help` | | | Show help message |

Note: in the JavaScript implementation, environment variables take precedence over CLI flags; in the C implementation, CLI flags override environment variables.

## Running a Network

### Two nodes

```bash
# JavaScript
node bin/naivecoin.js -p 3001 --name node1
node bin/naivecoin.js -p 3002 --name node2 --peers http://localhost:3001

# C (same flags)
errata-c/build/errata -p 3001 --name node1
errata-c/build/errata -p 3002 --name node2 --peers http://localhost:3001
```

### PM2

```bash
pm2 start processes.json
```

### Docker Compose

```bash
docker-compose up   # 3 nodes on ports 3001-3003
```

Nodes discover each other transitively -- if node2 connects to node1, and node3 connects to node2, all three end up peered.

## Data Storage

Each node stores its state in `data/{name}/`:

```
data/node1/blocks.json         # blockchain
data/node1/transactions.json   # pending mempool
data/node1/wallets.json        # wallets
```

## Wallets

### Create a wallet

Password must contain more than 4 words.

```bash
curl -X POST http://localhost:3001/operator/wallets \
  -H "Content-Type: application/json" \
  -d '{"password": "my super secret passphrase here"}'
```

Response:
```json
{"id": "a1b2c3...", "addresses": []}
```

### Generate an address

```bash
curl -X POST http://localhost:3001/operator/wallets/{walletId}/addresses \
  -H "password: my super secret passphrase here"
```

Response:
```json
{"address": "ed25519_public_key_hex"}
```

Addresses are Ed25519 public keys. Each new address is deterministically derived from the previous one.

### List wallets and addresses

```bash
curl http://localhost:3001/operator/wallets
curl http://localhost:3001/operator/wallets/{walletId}
curl http://localhost:3001/operator/wallets/{walletId}/addresses
```

### Check balance

```bash
curl http://localhost:3001/operator/{address}/balance
```

Returns `{"balance": 5000000000}`. All amounts are in satoshis (1 coin = 1,000,000,000 satoshis).

## Mining

### Mine a block

```bash
curl -X POST http://localhost:3001/miner/mine \
  -H "Content-Type: application/json" \
  -d '{"rewardAddress": "your_address", "feeAddress": "your_address"}'
```

`feeAddress` is optional and defaults to `rewardAddress`.

The miner:
1. Selects up to 2 pending transactions from the mempool
2. Creates a fee transaction (1 satoshi per included transaction)
3. Creates a reward transaction (5,000,000,000 satoshis)
4. Runs proof-of-work to find a valid nonce

**JavaScript:** spawns a single worker thread.

**C:** spawns one thread per CPU core plus one thread per CUDA GPU. By default all GPUs are used. Control GPU selection with the `--gpus` flag:

```bash
errata --gpus none          # CPU-only mining
errata --gpus all           # all GPUs (default)
errata --gpus 0             # single GPU (device 0)
errata --gpus 0,2           # specific GPUs by index
```

After each block is mined, the log reports elapsed time, total hashes, and hash rate:

```
[INFO] node1: Starting proof-of-work: 32 CPU thread(s) + 2 GPUs, difficulty 3051757
[INFO] node1: Block mined by GPU! nonce=122460 hash=0000017c... [0.3s, 4.19M hashes, 13.98 MH/s]
```

Hash rates are auto-scaled to H/s, KH/s, MH/s, GH/s, or TH/s.

### Fountain mining

A bootstrap mechanism for seeding coins into a new network. Mines a block to an ephemeral keypair with a known private key.

```bash
# Mine a fountain block
curl -X POST http://localhost:3001/fountain/mine

# Retrieve the ephemeral keypair (secret + public)
curl http://localhost:3001/fountain
```

Response:
```json
{"secretKey": "hex...", "publicKey": "hex..."}
```

The keypair is replaced when the fountain mines again. It persists across blocks mined by other nodes or received from the network.

### Difficulty adjustment

Difficulty recalculates every 60 blocks, targeting 1 block per minute:

- Compares actual time for the previous 60 blocks against the 3600-second target
- Adjusts the difficulty threshold proportionally
- Clamped to 4x change per epoch (can't swing more than 4x harder or easier)

## Transactions

Errata has one user-initiated transaction type: **pledge**.

### Creating a pledge

```bash
curl -X POST http://localhost:3001/operator/wallets/{walletId}/transactions/pledge \
  -H "Content-Type: application/json" \
  -H "password: my super secret passphrase here" \
  -d '{
    "fromAddress": "sender_public_key",
    "goalId": "project-alpha",
    "goalAddress": "recipient_public_key",
    "goalAmount": 10000000000,
    "amount": 5000000000,
    "changeAddress": "sender_public_key"
  }'
```

| Field | Description |
|-------|-------------|
| `fromAddress` | Source address (must belong to wallet) |
| `goalId` | Arbitrary string identifying the crowdfunding goal |
| `goalAddress` | Address that receives funds when the goal is met |
| `goalAmount` | Target amount in satoshis |
| `amount` | How much this pledge contributes |
| `changeAddress` | Where leftover funds go (defaults to `fromAddress`) |

### Direct transfers

A direct transfer is a pledge where `amount === goalAmount`. The goal is instantly met and the recipient can spend immediately.

```bash
curl -X POST http://localhost:3001/operator/wallets/{walletId}/transactions/pledge \
  -H "Content-Type: application/json" \
  -H "password: my super secret passphrase here" \
  -d '{
    "fromAddress": "sender_address",
    "goalId": "unique_transfer_id",
    "goalAddress": "recipient_address",
    "goalAmount": 1000000000,
    "amount": 1000000000
  }'
```

### Submitting a raw transaction

```bash
curl -X POST http://localhost:3001/blockchain/transactions \
  -H "Content-Type: application/json" \
  -d '{ ... transaction object ... }'
```

### How pledges work

**Locking rules:**
- Pledged funds are sent to the `goalAddress` but are **locked** until the total pledged by all participants reaches `goalAmount`
- Once the goal is met, the `goalAddress` can spend the pledged outputs
- If the goal is not met, the original pledger can reclaim their funds

**Supersession:**
- If a pledger sends a new pledge for the same `goalId`, it supersedes their previous pledge
- The pledger can always reclaim a superseded pledge
- The `goalAddress` can never spend superseded pledges

**Last-wins-per-address:**
- When calculating whether a goal is met, only the latest pledge from each sender counts
- This prevents a single address from inflating the total by pledging repeatedly

**Consistency:**
- All pledges sharing a `goalId` must specify the same `goalAddress` and `goalAmount`
- Mismatches are rejected

**Spacing (anti-spam):**
- Before a goal is "established", pledges must be spaced at least 5 blocks apart (`PLEDGE_MIN_SPACING`)
- A goal is established after 3 significant pledges appear with proper spacing (`PLEDGE_MIN_BLOCKS`)
- Dust pledges (below 5% of the current average pledge amount for the goal) don't count toward spacing
- After a goal is established, pledges can appear in any block

### Check pledge status

```bash
curl http://localhost:3001/blockchain/pledges/{goalId}
```

Response:
```json
{
  "goalId": "project-alpha",
  "goalAddress": "...",
  "goalAmount": 10000000000,
  "totalPledged": 7500000000,
  "met": false,
  "pledges": [
    {"transactionId": "...", "amount": 5000000000, "address": "..."},
    {"transactionId": "...", "amount": 2500000000, "address": "..."}
  ]
}
```

## Blockchain Queries

### Blocks

```bash
curl http://localhost:3001/blockchain/blocks              # all blocks
curl http://localhost:3001/blockchain/blocks/latest        # latest block
curl http://localhost:3001/blockchain/blocks/5             # by index
curl http://localhost:3001/blockchain/blocks/{hash}        # by hash (64 hex chars)
```

### Transactions

```bash
curl http://localhost:3001/blockchain/transactions                          # pending (unconfirmed)
curl http://localhost:3001/blockchain/blocks/transactions/{transactionId}   # confirmed (in a block)
curl http://localhost:3001/blockchain/transactions/unspent?address={addr}   # UTXOs for an address
```

### HTML views (JavaScript only)

When requesting with `Accept: text/html` from the JavaScript server (Swagger UI at `/api-docs/` is also JavaScript-only):

```bash
curl -H "Accept: text/html" http://localhost:3001/blockchain               # blockchain viewer
curl -H "Accept: text/html" http://localhost:3001/blockchain/transactions   # pending transactions
```

## P2P Network

### Peers

```bash
# List connected peers
curl http://localhost:3001/node/peers

# Connect to a new peer
curl -X POST http://localhost:3001/node/peers \
  -H "Content-Type: application/json" \
  -d '{"url": "http://localhost:3002"}'
```

### Transaction confirmations

```bash
curl http://localhost:3001/node/transactions/{transactionId}/confirmations
```

Returns `{"confirmations": 3}` -- the number of nodes (local + peers) that have the transaction in a block.

### Synchronization

- When a node connects to a peer, it fetches the latest block and pending transactions
- New blocks and transactions are broadcast to all peers automatically
- If a peer has a longer valid chain, the node replaces its own chain

## Transaction Types (Internal)

| Type | Created by | Description |
|------|-----------|-------------|
| `pledge` | User | Crowdfunding pledge (or direct transfer if amount = goalAmount) |
| `fee` | Miner | 1 satoshi per transaction included in the block |
| `reward` | Miner | 5,000,000,000 satoshis to the miner |

## Block Structure

```json
{
  "index": 1,
  "previousHash": "abc123...",
  "timestamp": 1771752703.426,
  "nonce": 5,
  "hash": "042a20...",
  "transactions": [...]
}
```

- `hash` = SHA256(index + previousHash + timestamp + JSON(transactions) + nonce)
- `difficulty` = parseInt(hash.substring(0, 14), 16) -- must be below the network target
- Max 2 user transactions + 1 fee + 1 reward per block

## Configuration

Constants in `lib/config.js` (JS) and `errata-c/src/config.h` (C). Do not change after blockchain initialization.

| Parameter | Value | Description |
|-----------|-------|-------------|
| `MINING_REWARD` | 5,000,000,000 | Satoshis per mined block |
| `FEE_PER_TRANSACTION` | 1 | Satoshis per transaction |
| `TRANSACTIONS_PER_BLOCK` | 2 | Max user transactions per block |
| `ADJUSTMENT_INTERVAL` | 60 | Blocks per difficulty epoch |
| `TARGET_BLOCK_TIME` | 60 | Target seconds between blocks |
| `INITIAL_DIFFICULTY` | 100,000,000,000,000 | Starting difficulty threshold |
| `PLEDGE_MIN_BLOCKS` | 3 | Pledge blocks needed to establish a goal |
| `PLEDGE_MIN_SPACING` | 5 | Min blocks between pledges before goal is established |

## UTXO Model

Errata uses an unspent transaction output (UTXO) model. Each transaction consumes previous outputs as inputs and creates new outputs. An address's balance is the sum of all its unspent outputs.

Pledge locking modifies UTXO availability:

| Scenario | Goal Address | Pledger |
|----------|-------------|---------|
| Goal not met | Cannot spend pledge output | Can reclaim pledge output |
| Goal met | Can spend pledge output | Cannot reclaim |
| Superseded pledge | Cannot spend | Can always reclaim |

## Utility Scripts

### collect-fountains.js

Continuously mines fountain blocks and sweeps the rewards to a destination address. Editable constants at the top of the file:

```bash
node collect-fountains.js
```

Each round: mines a fountain block on each node, collects the ephemeral keypairs, signs pledge transactions to sweep the coins, and mines confirmation blocks. Useful for seeding a test network with coins.

### monitor-blocktimes.js

Polls the blockchain and displays live block time tracking:

```bash
node monitor-blocktimes.js
```

Output shows per-block times, epoch averages, and a rolling 60-block average -- useful for watching difficulty converge toward the 60-second target.

```
Block  906 |  101.6s | epoch 15 [ 6/60] avg   25.9s | rolling avg    8.9s | zeros: 8
Block  907 |   10.3s | epoch 15 [ 7/60] avg   23.9s | rolling avg    9.0s | zeros: 8
```

## Testing

```bash
# JavaScript integration tests
npm test
npm run coverage

# C tests (after building)
errata-c/build/test_crypto    # Ed25519 and SHA-256 tests
errata-c/build/test_hashes    # Block hash validation
```

## npm Scripts

| Script | Command |
|--------|---------|
| `npm start` | `node bin/naivecoin.js` |
| `npm test` | `mocha` |
| `npm run compose:up` | `docker-compose up` |
| `npm run coverage` | `nyc mocha` |
