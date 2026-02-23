// Do not change these configurations after the blockchain is initialized
module.exports = {
    // INFO: The mining reward could decreases over time like bitcoin. See https://en.bitcoin.it/wiki/Mining#Reward.
    MINING_REWARD: 5000000000,
    // INFO: Usually it's a fee over transaction size (not quantity)
    FEE_PER_TRANSACTION: 1,
    // INFO: Usually the limit is determined by block size (not quantity)
    TRANSACTIONS_PER_BLOCK: 2,
    // Pledge spacing: pledges for a goal must appear in N blocks, at least M apart
    PLEDGE_MIN_BLOCKS: 3,
    PLEDGE_MIN_SPACING: 5,
    genesisBlock: {
        index: 0,
        previousHash: '0',
        timestamp: 1465154705,
        nonce: 0,
        transactions: [
            {
                id: '63ec3ac02f822450039df13ddf7c3c0f19bab4acd4dc928c62fcd78d5ebc6dba',
                hash: null,
                type: 'regular',
                data: {
                    inputs: [],
                    outputs: []
                }
            }
        ]
    },
    pow: {
        getDifficulty: (blocks, index) => {
            const ADJUSTMENT_INTERVAL = 60;  // recalculate every 60 blocks
            const TARGET_BLOCK_TIME = 60;    // target: 1 block per minute
            const TARGET_WINDOW_TIME = ADJUSTMENT_INTERVAL * TARGET_BLOCK_TIME; // 3600 seconds
            const INITIAL_DIFFICULTY = 100000000000000;

            let blockIndex = index || blocks.length;
            let currentEpoch = Math.floor(blockIndex / ADJUSTMENT_INTERVAL);

            // Walk through each completed epoch, adjusting difficulty iteratively
            let difficulty = INITIAL_DIFFICULTY;
            for (let epoch = 1; epoch <= currentEpoch; epoch++) {
                let startBlock = blocks[(epoch - 1) * ADJUSTMENT_INTERVAL];
                let endBlock = blocks[epoch * ADJUSTMENT_INTERVAL];

                if (!startBlock || !endBlock) break;

                let actualTime = endBlock.timestamp - startBlock.timestamp;

                // ratio > 1 means blocks were too slow → make easier (increase threshold)
                // ratio < 1 means blocks were too fast → make harder (decrease threshold)
                let ratio = actualTime / TARGET_WINDOW_TIME;
                ratio = Math.min(ratio, 4);    // clamp: no more than 4x easier
                ratio = Math.max(ratio, 0.25); // clamp: no more than 4x harder

                difficulty = Math.max(Math.floor(difficulty * ratio), 0);
            }

            return difficulty;
        }
    }
};