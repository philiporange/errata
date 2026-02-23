#!/usr/bin/env node
'use strict';

const http = require('http');

const NODE = 'http://localhost:3001';
const POLL_INTERVAL = 2000; // ms

function get(url) {
    return new Promise((resolve, reject) => {
        const urlObj = new URL(url);
        http.get({ hostname: urlObj.hostname, port: urlObj.port, path: urlObj.pathname + urlObj.search }, (res) => {
            let chunks = '';
            res.on('data', (c) => chunks += c);
            res.on('end', () => { try { resolve(JSON.parse(chunks)); } catch (e) { reject(e); } });
        }).on('error', reject);
    });
}

let lastIndex = 0;
let epochBlocks = [];  // block times in current epoch window
let allRecent = [];    // last 60 block times for rolling avg

async function poll() {
    try {
        const blocks = await get(`${NODE}/blockchain/blocks`);
        blocks.sort((a, b) => a.index - b.index);
        const n = blocks.length;

        if (lastIndex === 0) {
            // Initialize - compute recent block times
            lastIndex = blocks[n - 1].index;
            const start = Math.max(1, n - 60);
            for (let i = start; i < n; i++) {
                const dt = blocks[i].timestamp - blocks[i - 1].timestamp;
                allRecent.push(dt);
            }
            const currentEpochStart = Math.floor(lastIndex / 60) * 60;
            for (let i = 0; i < n; i++) {
                if (blocks[i].index > currentEpochStart && i > 0) {
                    epochBlocks.push(blocks[i].timestamp - blocks[i - 1].timestamp);
                }
            }
            printStatus(blocks[n - 1], blocks);
            return;
        }

        // Check for new blocks
        const latestIdx = blocks[n - 1].index;
        if (latestIdx > lastIndex) {
            for (let i = 0; i < n; i++) {
                if (blocks[i].index > lastIndex && i > 0) {
                    const dt = blocks[i].timestamp - blocks[i - 1].timestamp;
                    allRecent.push(dt);
                    if (allRecent.length > 60) allRecent.shift();

                    const epochNum = Math.floor(blocks[i].index / 60);
                    const prevEpoch = Math.floor(lastIndex / 60);
                    if (epochNum !== prevEpoch) {
                        epochBlocks = [];
                        console.log(`\n--- Epoch ${epochNum} (blocks ${epochNum * 60}-${epochNum * 60 + 59}) ---`);
                    }
                    epochBlocks.push(dt);
                    lastIndex = blocks[i].index;
                    printBlock(blocks[i], dt, blocks);
                }
            }
        }
    } catch (e) {
        // server might be busy mining
    }
}

function avg(arr) {
    if (arr.length === 0) return 0;
    return arr.reduce((a, b) => a + b, 0) / arr.length;
}

function printStatus(block, allBlocks) {
    const epochNum = Math.floor(block.index / 60);
    const epochAvg = avg(epochBlocks);
    const rollingAvg = avg(allRecent);
    console.log(`Monitoring from block ${block.index} (epoch ${epochNum})`);
    console.log(`Current epoch avg: ${epochAvg.toFixed(1)}s | Rolling 60-block avg: ${rollingAvg.toFixed(1)}s`);
    console.log(`--- Epoch ${epochNum} (blocks ${epochNum * 60}-${epochNum * 60 + 59}) ---`);
}

function printBlock(block, dt, allBlocks) {
    const epochNum = Math.floor(block.index / 60);
    const epochAvg = avg(epochBlocks);
    const rollingAvg = avg(allRecent);
    const epochProgress = block.index % 60;
    const diffStr = block.hash.match(/^(0+)/)?.[1]?.length || 0;

    process.stdout.write(
        `Block ${block.index} | ${dt.toFixed(1).padStart(6)}s | ` +
        `epoch ${epochNum} [${String(epochProgress).padStart(2)}/60] avg ${epochAvg.toFixed(1).padStart(6)}s | ` +
        `rolling avg ${rollingAvg.toFixed(1).padStart(6)}s | ` +
        `zeros: ${diffStr}\n`
    );
}

console.log('Block Time Monitor - targeting 60s/block');
console.log('=========================================');
poll();
setInterval(poll, POLL_INTERVAL);
