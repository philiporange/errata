const R = require('ramda');
const CryptoUtil = require('../util/cryptoUtil');
const CryptoEdDSAUtil = require('../util/cryptoEdDSAUtil');
const TransactionAssertionError = require('./transactionAssertionError');
const Config = require('../config');

/*
Transaction types: pledge, fee, reward

Pledge transaction - kickstarter-style accumulation to a goal (a direct transfer is a pledge where amount === goalAmount):
{
    "id": "...", "hash": "...", "type": "pledge",
    "data": {
        "inputs": [{ "transaction", "index", "amount", "address", "signature" }],
        "outputs": [{ "amount", "address" }],
        "pledge": {
            "goalId": "abc123...",
            "goalAddress": "<address>",
            "goalAmount": 10000
        }
    }
}
*/

class Transaction {
    construct() {
        this.id = null;
        this.hash = null;
        this.type = null;
        this.data = {
            inputs: [],
            outputs: []
        };
    }

    toHash() {
        // INFO: There are different implementations of the hash algorithm, for example: https://en.bitcoin.it/wiki/Hashcash
        return CryptoUtil.hash(this.id + this.type + JSON.stringify(this.data));
    }

    check() {
        // Check if the transaction hash is correct
        let isTransactionHashValid = this.hash == this.toHash();

        if (!isTransactionHashValid) {
            console.error(`Invalid transaction hash '${this.hash}'`);
            throw new TransactionAssertionError(`Invalid transaction hash '${this.hash}'`, this);
        }

        // Check if the signature of all input transactions are correct (transaction data is signed by the public key of the address)
        R.map((txInput) => {
            let txInputHash = CryptoUtil.hash({
                transaction: txInput.transaction,
                index: txInput.index,
                address: txInput.address
            });
            let isValidSignature = CryptoEdDSAUtil.verifySignature(txInput.address, txInput.signature, txInputHash);

            if (!isValidSignature) {
                console.error(`Invalid transaction input signature '${JSON.stringify(txInput)}'`);
                throw new TransactionAssertionError(`Invalid transaction input signature '${JSON.stringify(txInput)}'`, txInput);
            }
        }, this.data.inputs);


        if (this.type == 'pledge') {
            // Shared balance checks for both user-initiated transaction types
            let sumOfInputsAmount = R.sum(R.map(R.prop('amount'), this.data.inputs));
            let sumOfOutputsAmount = R.sum(R.map(R.prop('amount'), this.data.outputs));

            let negativeOutputsFound = 0;
            for (let i = 0; i < this.data.outputs.length; i++) {
                if (this.data.outputs[i].amount < 0) {
                    negativeOutputsFound++;
                }
            }

            if (negativeOutputsFound > 0) {
                console.error(`Transaction has negative output(s): '${negativeOutputsFound}'`);
                throw new TransactionAssertionError(`Transaction has negative output(s): '${negativeOutputsFound}'`);
            }

            if (!R.gte(sumOfInputsAmount, sumOfOutputsAmount)) {
                console.error(`Invalid transaction balance: inputs sum '${sumOfInputsAmount}', outputs sum '${sumOfOutputsAmount}'`);
                throw new TransactionAssertionError(`Invalid transaction balance: inputs sum '${sumOfInputsAmount}', outputs sum '${sumOfOutputsAmount}'`, { sumOfInputsAmount, sumOfOutputsAmount });
            }

            let isEnoughFee = (sumOfInputsAmount - sumOfOutputsAmount) >= Config.FEE_PER_TRANSACTION;
            if (!isEnoughFee) {
                console.error(`Not enough fee: expected '${Config.FEE_PER_TRANSACTION}' got '${(sumOfInputsAmount - sumOfOutputsAmount)}'`);
                throw new TransactionAssertionError(`Not enough fee: expected '${Config.FEE_PER_TRANSACTION}' got '${(sumOfInputsAmount - sumOfOutputsAmount)}'`, { sumOfInputsAmount, sumOfOutputsAmount, FEE_PER_TRANSACTION: Config.FEE_PER_TRANSACTION });
            }
        }

        // Pledge-specific structural checks (blockchain-level consistency happens in Blockchain.checkTransaction)
        if (this.type == 'pledge') {
            let pledge = this.data.pledge;
            if (!pledge) {
                throw new TransactionAssertionError('Pledge transaction missing pledge data');
            }
            if (!pledge.goalId || typeof pledge.goalId !== 'string') {
                throw new TransactionAssertionError('Pledge transaction missing goalId');
            }
            if (!pledge.goalAddress || typeof pledge.goalAddress !== 'string') {
                throw new TransactionAssertionError('Pledge transaction missing goalAddress');
            }
            if (!Number.isInteger(pledge.goalAmount) || pledge.goalAmount <= 0) {
                throw new TransactionAssertionError(`Invalid pledge goalAmount: '${pledge.goalAmount}'`);
            }
            // The primary output (first output) must go to the goalAddress
            if (this.data.outputs.length === 0 || this.data.outputs[0].address !== pledge.goalAddress) {
                throw new TransactionAssertionError('Pledge primary output must go to goalAddress');
            }
        }

        return true;
    }

    static fromJson(data) {
        let transaction = new Transaction();
        R.forEachObjIndexed((value, key) => { transaction[key] = value; }, data);
        transaction.hash = transaction.toHash();
        return transaction;
    }
}

module.exports = Transaction;
