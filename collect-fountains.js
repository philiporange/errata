#!/usr/bin/env node
'use strict';

console.debug = () => {};

const CryptoUtil = require('./lib/util/cryptoUtil');
const CryptoEdDSAUtil = require('./lib/util/cryptoEdDSAUtil');
const Transaction = require('./lib/blockchain/transaction');
const http = require('http');

const DESTINATION = '0a449f3288469aaec6f822b9c1ea9601a91a4c1e486afb916b884935e9f3ae37';
const FEE = 1;
const NODES = [
    'http://localhost:3001',
    'http://localhost:3002',
    'http://localhost:3003',
];

function request(method, url, body) {
    return new Promise((resolve, reject) => {
        const urlObj = new URL(url);
        const opts = {
            hostname: urlObj.hostname,
            port: urlObj.port,
            path: urlObj.pathname + urlObj.search,
            method,
            headers: {}
        };

        const data = body ? JSON.stringify(body) : null;
        if (data) {
            opts.headers['Content-Type'] = 'application/json';
            opts.headers['Content-Length'] = Buffer.byteLength(data);
        }

        const req = http.request(opts, (res) => {
            let chunks = '';
            res.on('data', (chunk) => chunks += chunk);
            res.on('end', () => {
                try { resolve(JSON.parse(chunks)); }
                catch (e) { reject(new Error(chunks || 'Empty response')); }
            });
        });
        req.on('error', reject);
        // No timeout — let mines take as long as needed
        if (data) req.write(data);
        req.end();
    });
}

function get(url) { return request('GET', url); }
function post(url, body) { return request('POST', url, body || {}); }

function buildTransferTx(secretKey, publicKey, utxos, destAddress) {
    const totalInput = utxos.reduce((sum, u) => sum + u.amount, 0);
    const sendAmount = totalInput - FEE - 1;

    const inputs = utxos.map((utxo) => {
        const txiHash = CryptoUtil.hash({
            transaction: utxo.transaction,
            index: utxo.index,
            address: utxo.address
        });
        const keyPair = CryptoEdDSAUtil.generateKeyPairFromSecret(secretKey);
        const signature = CryptoEdDSAUtil.signHash(keyPair, txiHash);
        return Object.assign({}, utxo, { signature });
    });

    const goalId = CryptoUtil.randomId(64);
    return Transaction.fromJson({
        id: CryptoUtil.randomId(64),
        hash: null,
        type: 'pledge',
        data: {
            inputs,
            outputs: [
                { amount: sendAmount, address: destAddress },
                { amount: 1, address: publicKey }
            ],
            pledge: { goalId, goalAddress: destAddress, goalAmount: sendAmount }
        }
    });
}

async function collectRound(roundNum) {
    process.stdout.write(`Round ${roundNum}: `);

    const keypairs = [];
    for (const node of NODES) {
        try {
            const kp = await get(`${node}/fountain`);
            if (kp && kp.publicKey) keypairs.push(kp);
        } catch (e) {}
    }

    for (const node of NODES) {
        try {
            const result = await post(`${node}/fountain/mine`);
            if (result && result.index) process.stdout.write(`#${result.index} `);
            else process.stdout.write('ERR ');
        } catch (e) {
            process.stdout.write('ERR ');
        }
    }

    for (const node of NODES) {
        try {
            const kp = await get(`${node}/fountain`);
            if (kp && kp.publicKey && !keypairs.find(k => k.publicKey === kp.publicKey)) {
                keypairs.push(kp);
            }
        } catch (e) {}
    }

    let swept = 0;
    for (const kp of keypairs) {
        try {
            const utxos = await get(`${NODES[0]}/blockchain/transactions/unspent?address=${kp.publicKey}`);
            if (!utxos || utxos.length === 0) continue;
            const total = utxos.reduce((s, u) => s + u.amount, 0);
            if (total <= FEE + 1) continue;
            const tx = buildTransferTx(kp.secretKey, kp.publicKey, utxos, DESTINATION);
            const submitted = await post(`${NODES[0]}/blockchain/transactions`, tx);
            if (submitted && submitted.hash) swept++;
        } catch (e) {}
    }

    let pending = await get(`${NODES[0]}/blockchain/transactions`).catch(() => []);
    while (pending && pending.length > 0) {
        try {
            const b = await post(`${NODES[0]}/miner/mine`, { rewardAddress: DESTINATION, feeAddress: DESTINATION });
            if (b && b.index) process.stdout.write(`+${b.index} `);
            else break;
        } catch (e) { break; }
        pending = await get(`${NODES[0]}/blockchain/transactions`).catch(() => []);
    }

    const balance = await get(`${NODES[0]}/operator/${DESTINATION}/balance`);
    console.log(`| swept ${swept} | bal: ${balance ? balance.balance.toLocaleString() : '?'}`);
}

async function main() {
    console.log(`Collecting to: ${DESTINATION.substring(0, 16)}...`);
    let round = 1;
    while (true) {
        await collectRound(round++);
    }
}

main().catch(console.error);
