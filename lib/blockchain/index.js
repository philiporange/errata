const EventEmitter = require('events');
const R = require('ramda');
const Db = require('../util/db');
const Blocks = require('./blocks');
const Block = require('./block');
const Transactions = require('./transactions');
const TransactionAssertionError = require('./transactionAssertionError');
const BlockAssertionError = require('./blockAssertionError');
const BlockchainAssertionError = require('./blockchainAssertionError');
const Config = require('../config');

// Database settings
const BLOCKCHAIN_FILE = 'blocks.json';
const TRANSACTIONS_FILE = 'transactions.json';

class Blockchain {
    constructor(dbName) {
        this.blocksDb = new Db('data/' + dbName + '/' + BLOCKCHAIN_FILE, new Blocks());
        this.transactionsDb = new Db('data/' + dbName + '/' + TRANSACTIONS_FILE, new Transactions());

        // INFO: In this implementation the database is a file and every time data is saved it rewrites the file, probably it should be a more robust database for performance reasons
        this.blocks = this.blocksDb.read(Blocks);
        this.transactions = this.transactionsDb.read(Transactions);

        // Some places uses the emitter to act after some data is changed
        this.emitter = new EventEmitter();
        this.init();
    }

    init() {
        // Create the genesis block if the blockchain is empty
        if (this.blocks.length == 0) {
            console.info('Blockchain empty, adding genesis block');
            this.blocks.push(Block.genesis);
            this.blocksDb.write(this.blocks);
        }

        // Remove transactions that are in the blockchain
        console.info('Removing transactions that are in the blockchain');
        R.forEach(this.removeBlockTransactionsFromTransactions.bind(this), this.blocks);
    }

    getAllBlocks() {
        return this.blocks;
    }

    getBlockByIndex(index) {
        return R.find(R.propEq('index', index), this.blocks);
    }

    getBlockByHash(hash) {
        return R.find(R.propEq('hash', hash), this.blocks);
    }

    getLastBlock() {
        return R.last(this.blocks);
    }

    getDifficulty(index) {        
        // Calculates the difficulty based on the index since the difficulty value increases every X blocks.
        return Config.pow.getDifficulty(this.blocks, index);        
    }

    getAllTransactions() {
        return this.transactions;
    }

    getTransactionById(id) {
        return R.find(R.propEq('id', id), this.transactions);
    }

    getTransactionFromBlocks(transactionId) {
        return R.find(R.compose(R.find(R.propEq('id', transactionId)), R.prop('transactions')), this.blocks);
    }

    replaceChain(newBlockchain) {
        // It doesn't make sense to replace this blockchain by a smaller one
        if (newBlockchain.length <= this.blocks.length) {
            console.error('Blockchain shorter than the current blockchain');
            throw new BlockchainAssertionError('Blockchain shorter than the current blockchain');
        }

        // Verify if the new blockchain is correct
        this.checkChain(newBlockchain);

        // Get the blocks that diverges from our blockchain
        console.info('Received blockchain is valid. Replacing current blockchain with received blockchain');
        let newBlocks = R.takeLast(newBlockchain.length - this.blocks.length, newBlockchain);

        // Add each new block to the blockchain
        R.forEach((block) => {
            this.addBlock(block, false);
        }, newBlocks);

        this.emitter.emit('blockchainReplaced', newBlocks);
    }

    checkChain(blockchainToValidate) {
        // Check if the genesis block is the same
        if (JSON.stringify(blockchainToValidate[0]) !== JSON.stringify(Block.genesis)) {
            console.error('Genesis blocks aren\'t the same');
            throw new BlockchainAssertionError('Genesis blocks aren\'t the same');
        }

        // Compare every block to the previous one (it skips the first one, because it was verified before)
        try {
            for (let i = 1; i < blockchainToValidate.length; i++) {
                this.checkBlock(blockchainToValidate[i], blockchainToValidate[i - 1], blockchainToValidate);
            }
        } catch (ex) {
            console.error('Invalid block sequence');
            throw new BlockchainAssertionError('Invalid block sequence', null, ex);
        }
        return true;
    }

    addBlock(newBlock, emit = true) {
        // It only adds the block if it's valid (we need to compare to the previous one)
        if (this.checkBlock(newBlock, this.getLastBlock())) {
            this.blocks.push(newBlock);
            this.blocksDb.write(this.blocks);

            // After adding the block it removes the transactions of this block from the list of pending transactions
            this.removeBlockTransactionsFromTransactions(newBlock);

            console.info(`Block added: ${newBlock.hash}`);
            console.debug(`Block added: ${JSON.stringify(newBlock)}`);
            if (emit) this.emitter.emit('blockAdded', newBlock);

            return newBlock;
        }
    }

    addTransaction(newTransaction, emit = true) {
        // It only adds the transaction if it's valid
        if (this.checkTransaction(newTransaction, this.blocks)) {
            this.transactions.push(newTransaction);
            this.transactionsDb.write(this.transactions);

            console.info(`Transaction added: ${newTransaction.id}`);
            console.debug(`Transaction added: ${JSON.stringify(newTransaction)}`);
            if (emit) this.emitter.emit('transactionAdded', newTransaction);

            return newTransaction;
        }
    }

    removeBlockTransactionsFromTransactions(newBlock) {
        this.transactions = R.reject((transaction) => { return R.find(R.propEq('id', transaction.id), newBlock.transactions); }, this.transactions);
        this.transactionsDb.write(this.transactions);
    }

    checkBlock(newBlock, previousBlock, referenceBlockchain = this.blocks) {
        const blockHash = newBlock.toHash();

        if (previousBlock.index + 1 !== newBlock.index) { // Check if the block is the last one
            console.error(`Invalid index: expected '${previousBlock.index + 1}' got '${newBlock.index}'`);
            throw new BlockAssertionError(`Invalid index: expected '${previousBlock.index + 1}' got '${newBlock.index}'`);
        } else if (previousBlock.hash !== newBlock.previousHash) { // Check if the previous block is correct
            console.error(`Invalid previoushash: expected '${previousBlock.hash}' got '${newBlock.previousHash}'`);
            throw new BlockAssertionError(`Invalid previoushash: expected '${previousBlock.hash}' got '${newBlock.previousHash}'`);
        } else if (blockHash !== newBlock.hash) { // Check if the hash is correct
            console.error(`Invalid hash: expected '${blockHash}' got '${newBlock.hash}'`);
            throw new BlockAssertionError(`Invalid hash: expected '${blockHash}' got '${newBlock.hash}'`);
        } else if (newBlock.getDifficulty() >= this.getDifficulty(newBlock.index)) { // If the difficulty level of the proof-of-work challenge is correct
            console.error(`Invalid proof-of-work difficulty: expected '${newBlock.getDifficulty()}' to be smaller than '${this.getDifficulty(newBlock.index)}'`);
            throw new BlockAssertionError(`Invalid proof-of-work difficulty: expected '${newBlock.getDifficulty()}' be smaller than '${this.getDifficulty()}'`);
        }

        // INFO: Here it would need to check if the block follows some expectation regarging the minimal number of transactions, value or data size to avoid empty blocks being mined.

        // For each transaction in this block, check if it is valid
        R.forEach(this.checkTransaction.bind(this), newBlock.transactions, referenceBlockchain);

        // Check if the sum of output transactions are equal the sum of input transactions + MINING_REWARD (representing the reward for the block miner)
        let sumOfInputsAmount = R.sum(R.flatten(R.map(R.compose(R.map(R.prop('amount')), R.prop('inputs'), R.prop('data')), newBlock.transactions))) + Config.MINING_REWARD;
        let sumOfOutputsAmount = R.sum(R.flatten(R.map(R.compose(R.map(R.prop('amount')), R.prop('outputs'), R.prop('data')), newBlock.transactions)));

        let isInputsAmountGreaterOrEqualThanOutputsAmount = R.gte(sumOfInputsAmount, sumOfOutputsAmount);

        if (!isInputsAmountGreaterOrEqualThanOutputsAmount) {
            console.error(`Invalid block balance: inputs sum '${sumOfInputsAmount}', outputs sum '${sumOfOutputsAmount}'`);
            throw new BlockAssertionError(`Invalid block balance: inputs sum '${sumOfInputsAmount}', outputs sum '${sumOfOutputsAmount}'`, { sumOfInputsAmount, sumOfOutputsAmount });
        }

        // Check if there is double spending
        let listOfTransactionIndexInputs = R.flatten(R.map(R.compose(R.map(R.compose(R.join('|'), R.props(['transaction', 'index']))), R.prop('inputs'), R.prop('data')), newBlock.transactions));
        let doubleSpendingList = R.filter((x) => x >= 2, R.map(R.length, R.groupBy(x => x)(listOfTransactionIndexInputs)));

        if (R.keys(doubleSpendingList).length) {
            console.error(`There are unspent output transactions being used more than once: unspent output transaction: '${R.keys(doubleSpendingList).join(', ')}'`);
            throw new BlockAssertionError(`There are unspent output transactions being used more than once: unspent output transaction: '${R.keys(doubleSpendingList).join(', ')}'`);
        }

        // Check if there is only 1 fee transaction and 1 reward transaction;
        let transactionsByType = R.countBy(R.prop('type'), newBlock.transactions);
        if (transactionsByType.fee && transactionsByType.fee > 1) {
            console.error(`Invalid fee transaction count: expected '1' got '${transactionsByType.fee}'`);
            throw new BlockAssertionError(`Invalid fee transaction count: expected '1' got '${transactionsByType.fee}'`);
        }

        if (transactionsByType.reward && transactionsByType.reward > 1) {
            console.error(`Invalid reward transaction count: expected '1' got '${transactionsByType.reward}'`);
            throw new BlockAssertionError(`Invalid reward transaction count: expected '1' got '${transactionsByType.reward}'`);
        }

        return true;
    }

    checkTransaction(transaction, referenceBlockchain = this.blocks) {

        // Check the transaction
        transaction.check(transaction);

        // Verify if the transaction isn't already in the blockchain
        let isNotInBlockchain = R.all((block) => {
            return R.none(R.propEq('id', transaction.id), block.transactions);
        }, referenceBlockchain);

        if (!isNotInBlockchain) {
            console.error(`Transaction '${transaction.id}' is already in the blockchain`);
            throw new TransactionAssertionError(`Transaction '${transaction.id}' is already in the blockchain`, transaction);
        }

        // Verify if all input transactions are unspent in the blockchain
        let isInputTransactionsUnspent = R.all(R.equals(false), R.flatten(R.map((txInput) => {
            return R.map(
                R.pipe(
                    R.prop('transactions'),
                    R.map(R.pipe(
                        R.path(['data', 'inputs']),
                        R.contains({ transaction: txInput.transaction, index: txInput.index })
                    ))
                ), referenceBlockchain);
        }, transaction.data.inputs)));

        if (!isInputTransactionsUnspent) {
            console.error(`Not all inputs are unspent for transaction '${transaction.id}'`);
            throw new TransactionAssertionError(`Not all inputs are unspent for transaction '${transaction.id}'`, transaction.data.inputs);
        }

        // Pledge consistency: all pledges for the same goalId must have the same goalAddress and goalAmount
        if (transaction.type === 'pledge') {
            let pledge = transaction.data.pledge;
            R.forEach((block) => {
                R.forEach((tx) => {
                    if (tx.type === 'pledge' && tx.data.pledge && tx.data.pledge.goalId === pledge.goalId) {
                        if (tx.data.pledge.goalAddress !== pledge.goalAddress) {
                            throw new TransactionAssertionError(`Pledge goalAddress mismatch for goalId '${pledge.goalId}': expected '${tx.data.pledge.goalAddress}' got '${pledge.goalAddress}'`);
                        }
                        if (tx.data.pledge.goalAmount !== pledge.goalAmount) {
                            throw new TransactionAssertionError(`Pledge goalAmount mismatch for goalId '${pledge.goalId}': expected '${tx.data.pledge.goalAmount}' got '${pledge.goalAmount}'`);
                        }
                    }
                }, block.transactions);
            }, referenceBlockchain);

            // Pledge spacing: before goal is established, pledges must be spaced M blocks apart
            let n = Config.PLEDGE_MIN_BLOCKS;
            let m = Config.PLEDGE_MIN_SPACING;

            // Collect all pledge amounts for this goalId to compute the average
            let pledgeAmounts = [];
            R.forEach((block) => {
                R.forEach((tx) => {
                    if (tx.type === 'pledge' && tx.data.pledge && tx.data.pledge.goalId === pledge.goalId) {
                        pledgeAmounts.push(tx.data.outputs[0].amount);
                    }
                }, block.transactions);
            }, referenceBlockchain);

            let avgPledge = pledgeAmounts.length > 0 ? R.sum(pledgeAmounts) / pledgeAmounts.length : 0;
            let minSignificantAmount = avgPledge * 0.05;

            // Collect block indices that contain significant pledges for this goalId
            // (dust pledges below 5% of the current average don't count toward spacing)
            let pledgeBlockIndices = [];
            R.forEach((block) => {
                let hasSignificantPledge = R.any((tx) =>
                    tx.type === 'pledge' && tx.data.pledge && tx.data.pledge.goalId === pledge.goalId
                    && tx.data.outputs[0].amount >= minSignificantAmount
                , block.transactions);
                if (hasSignificantPledge) {
                    pledgeBlockIndices.push(block.index);
                }
            }, referenceBlockchain);

            // Greedy algorithm: count spaced pledge blocks
            pledgeBlockIndices.sort((a, b) => a - b);
            let spacedCount = 0;
            let lastPicked = -Infinity;
            for (let idx of pledgeBlockIndices) {
                if (idx - lastPicked >= m) {
                    spacedCount++;
                    lastPicked = idx;
                }
            }

            // If goal is not yet established, enforce spacing
            if (spacedCount < n && pledgeBlockIndices.length > 0) {
                let lastPledgeBlockIndex = pledgeBlockIndices[pledgeBlockIndices.length - 1];
                if (referenceBlockchain.length - lastPledgeBlockIndex < m) {
                    throw new TransactionAssertionError(`Pledge too soon for goalId '${pledge.goalId}': next pledge must be at least ${m} blocks after block ${lastPledgeBlockIndex} (earliest block ${lastPledgeBlockIndex + m}, current block ${referenceBlockchain.length})`);
                }
            }
        }

        return true;
    }

    getPledgeTotalForGoal(goalId) {
        // Last-wins-per-address: latest pledge from each sender replaces previous
        let pledgeMap = new Map(); // senderAddress -> amount
        const scan = (tx) => {
            if (tx.type === 'pledge' && tx.data.pledge && tx.data.pledge.goalId === goalId) {
                let senderAddress = tx.data.inputs[0] ? tx.data.inputs[0].address : null;
                let amount = tx.data.outputs[0].amount;
                pledgeMap.set(senderAddress, amount);
            }
        };
        R.forEach((block) => { R.forEach(scan, block.transactions); }, this.blocks);
        R.forEach(scan, this.transactions);
        let total = 0;
        pledgeMap.forEach((amount) => { total += amount; });
        return total;
    }

    getPledgeInfoForGoal(goalId) {
        let goalAddress = null;
        let goalAmount = null;
        // Last-wins-per-address: latest pledge from each sender replaces previous
        let pledgeMap = new Map(); // senderAddress -> {transactionId, amount, address}
        const scan = (tx) => {
            if (tx.type === 'pledge' && tx.data.pledge && tx.data.pledge.goalId === goalId) {
                goalAddress = tx.data.pledge.goalAddress;
                goalAmount = tx.data.pledge.goalAmount;
                let pledgeAmount = tx.data.outputs[0].amount;
                let senderAddress = tx.data.inputs[0] ? tx.data.inputs[0].address : null;
                pledgeMap.set(senderAddress, { transactionId: tx.id, amount: pledgeAmount, address: senderAddress });
            }
        };
        R.forEach((block) => { R.forEach(scan, block.transactions); }, this.blocks);
        R.forEach(scan, this.transactions);
        let pledges = Array.from(pledgeMap.values());
        let total = 0;
        pledges.forEach((p) => { total += p.amount; });
        return { goalId, goalAddress, goalAmount, totalPledged: total, met: goalAmount !== null && total >= goalAmount, pledges };
    }

    getUnspentTransactionsForAddress(address) {
        const selectTxs = (transaction) => {
            let index = 0;
            // Create a list of all transactions outputs found for an address (or all).
            R.forEach((txOutput) => {
                if (address && txOutput.address == address) {
                    txOutputs.push({
                        transaction: transaction.id,
                        index: index,
                        amount: txOutput.amount,
                        address: txOutput.address
                    });
                }
                index++;
            }, transaction.data.outputs);

            // Create a list of all transactions inputs found for an address (or all).
            R.forEach((txInput) => {
                if (address && txInput.address != address) return;

                txInputs.push({
                    transaction: txInput.transaction,
                    index: txInput.index,
                    amount: txInput.amount,
                    address: txInput.address
                });
            }, transaction.data.inputs);

            // Track pledge outputs for locking logic
            if (transaction.type === 'pledge' && transaction.data.pledge) {
                let senderAddr = transaction.data.inputs[0] ? transaction.data.inputs[0].address : null;
                pledgeOutputs.push({
                    transaction: transaction.id,
                    index: 0, // first output is the pledge to goalAddress
                    goalId: transaction.data.pledge.goalId,
                    goalAddress: transaction.data.pledge.goalAddress,
                    senderAddress: senderAddr
                });
                // Track latest pledge tx per (goalId, sender) for supersession logic
                latestPledgeTx.set(transaction.data.pledge.goalId + '|' + senderAddr, transaction.id);
            }
        };

        // Considers both transactions in block and unconfirmed transactions (enabling transaction chain)
        let txOutputs = [];
        let txInputs = [];
        let pledgeOutputs = [];
        let latestPledgeTx = new Map(); // "goalId|senderAddress" -> transactionId
        R.forEach(R.pipe(R.prop('transactions'), R.forEach(selectTxs)), this.blocks);
        R.forEach(selectTxs, this.transactions);

        // Cross both lists and find transactions outputs without a corresponding transaction input
        let unspentTransactionOutput = [];
        R.forEach((txOutput) => {
            if (!R.any((txInput) => txInput.transaction == txOutput.transaction && txInput.index == txOutput.index, txInputs)) {
                unspentTransactionOutput.push(txOutput);
            }
        }, txOutputs);

        // Apply pledge locking: filter out locked pledge outputs
        let self = this;
        unspentTransactionOutput = R.filter((utxo) => {
            let pledgeInfo = R.find((p) => p.transaction === utxo.transaction && p.index === utxo.index, pledgeOutputs);
            if (!pledgeInfo) return true; // not a pledge output, keep it

            // Check if this pledge is superseded (a newer pledge from the same sender for the same goal exists)
            let key = pledgeInfo.goalId + '|' + pledgeInfo.senderAddress;
            let latestTxId = latestPledgeTx.get(key);
            let isSuperseded = latestTxId !== pledgeInfo.transaction;

            if (isSuperseded) {
                // Superseded pledge: sender can always reclaim, goalAddress can never spend
                if (address === pledgeInfo.senderAddress) return true;
                if (address === pledgeInfo.goalAddress) return false;
                return true;
            }

            // Non-superseded (current) pledge: existing lock rules apply
            let info = self.getPledgeInfoForGoal(pledgeInfo.goalId);
            let goalMet = info.met;

            if (address === pledgeInfo.goalAddress) {
                // Goal address can only spend if goal is met
                return goalMet;
            } else if (address === pledgeInfo.senderAddress) {
                // Pledger can reclaim if goal is NOT met
                return !goalMet;
            }
            return true;
        }, unspentTransactionOutput);

        return unspentTransactionOutput;
    }
}

module.exports = Blockchain;
