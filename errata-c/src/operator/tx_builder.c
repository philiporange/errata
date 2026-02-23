#include "operator/tx_builder.h"
#include "crypto/crypto_util.h"
#include "crypto/crypto_eddsa.h"
#include "json/json_serialize.h"
#include "config.h"
#include "cJSON.h"

#include <stdlib.h>
#include <string.h>

/* ---------------------------------------------------------------------------
 * txbuilder_create
 * Allocate a zeroed-out TxBuilder.
 * ------------------------------------------------------------------------- */
TxBuilder *txbuilder_create(void) {
    TxBuilder *tb = calloc(1, sizeof(TxBuilder));
    return tb;
}

/* ---------------------------------------------------------------------------
 * txbuilder_from
 * Copy a UTXO array into the builder.
 * ------------------------------------------------------------------------- */
void txbuilder_from(TxBuilder *tb, UTXO *utxos, int count) {
    if (!tb) return;

    /* Free any previous UTXOs */
    free(tb->utxos);

    tb->num_utxos = count;
    if (count > 0) {
        tb->utxos = malloc(count * sizeof(UTXO));
        memcpy(tb->utxos, utxos, count * sizeof(UTXO));
    } else {
        tb->utxos = NULL;
    }
}

/* ---------------------------------------------------------------------------
 * txbuilder_to
 * Set the output address and total amount.
 * ------------------------------------------------------------------------- */
void txbuilder_to(TxBuilder *tb, const char *address, int64_t amount) {
    if (!tb) return;
    free(tb->outputAddress);
    tb->outputAddress = strdup(address);
    tb->totalAmount = amount;
}

/* ---------------------------------------------------------------------------
 * txbuilder_change
 * Set the change address.
 * ------------------------------------------------------------------------- */
void txbuilder_change(TxBuilder *tb, const char *address) {
    if (!tb) return;
    free(tb->changeAddress);
    tb->changeAddress = strdup(address);
}

/* ---------------------------------------------------------------------------
 * txbuilder_fee
 * Set the fee amount.
 * ------------------------------------------------------------------------- */
void txbuilder_fee(TxBuilder *tb, int64_t amount) {
    if (!tb) return;
    tb->feeAmount = amount;
}

/* ---------------------------------------------------------------------------
 * txbuilder_sign
 * Set the secret key used for signing inputs.
 * ------------------------------------------------------------------------- */
void txbuilder_sign(TxBuilder *tb, const char *secretKey) {
    if (!tb) return;
    free(tb->secretKey);
    tb->secretKey = strdup(secretKey);
}

/* ---------------------------------------------------------------------------
 * txbuilder_pledge
 * Set pledge data (also implies type="pledge").
 * ------------------------------------------------------------------------- */
void txbuilder_pledge(TxBuilder *tb, const char *goalId, const char *goalAddr, int64_t goalAmount) {
    if (!tb) return;
    free(tb->goalId);
    free(tb->goalAddress);
    tb->goalId = strdup(goalId);
    tb->goalAddress = strdup(goalAddr);
    tb->goalAmount = goalAmount;
}

/* ---------------------------------------------------------------------------
 * txbuilder_build
 * Build the final Transaction:
 *  1. Calculate change = sum(utxo amounts) - totalAmount - feeAmount
 *  2. For each UTXO: hash = SHA256(JSON({transaction,index,address})), sign with Ed25519
 *  3. Create outputs: [{amount: totalAmount, address: outputAddress},
 *                      {amount: change, address: changeAddress}] (skip change if <= 0)
 *  4. Build Transaction with random id, type="pledge", data={inputs, outputs, pledge}
 *  5. Call transaction_compute_hash
 * ------------------------------------------------------------------------- */
Transaction *txbuilder_build(TxBuilder *tb) {
    if (!tb || !tb->utxos || !tb->outputAddress) return NULL;

    /* Calculate total UTXO amount */
    int64_t utxo_sum = 0;
    for (int i = 0; i < tb->num_utxos; i++)
        utxo_sum += tb->utxos[i].amount;

    int64_t changeAmount = utxo_sum - tb->totalAmount - tb->feeAmount;

    /* Build inputs: sign each UTXO */
    int num_inputs = tb->num_utxos;
    TxInput *inputs = calloc(num_inputs, sizeof(TxInput));

    for (int i = 0; i < num_inputs; i++) {
        UTXO *utxo = &tb->utxos[i];

        inputs[i].transaction = strdup(utxo->transaction);
        inputs[i].index = utxo->index;
        inputs[i].amount = utxo->amount;
        inputs[i].address = strdup(utxo->address);

        /* hash = SHA256(JSON.stringify({transaction, index, address})) */
        char *input_json = json_serialize_tx_input_for_hash(
            utxo->transaction, utxo->index, utxo->address);
        char msg_hash[65];
        crypto_sha256_hex(input_json, strlen(input_json), msg_hash);
        free(input_json);

        /* Sign with Ed25519 */
        char sig_hex[129];
        eddsa_sign_hash(tb->secretKey, msg_hash, sig_hex);
        inputs[i].signature = strdup(sig_hex);
    }

    /* Build outputs */
    int num_outputs = 1;
    if (changeAmount > 0)
        num_outputs = 2;

    TxOutput *outputs = calloc(num_outputs, sizeof(TxOutput));

    /* Primary output: to goalAddress with totalAmount */
    outputs[0].amount = tb->totalAmount;
    outputs[0].address = strdup(tb->outputAddress);

    /* Change output (if any) */
    if (changeAmount > 0) {
        outputs[1].amount = changeAmount;
        outputs[1].address = strdup(tb->changeAddress ? tb->changeAddress : tb->outputAddress);
    }

    /* Build the Transaction */
    Transaction *tx = calloc(1, sizeof(Transaction));

    crypto_random_id(tx->id, 64);
    strncpy(tx->type, "pledge", sizeof(tx->type) - 1);
    tx->type[sizeof(tx->type) - 1] = '\0';

    tx->data.inputs = inputs;
    tx->data.num_inputs = num_inputs;
    tx->data.outputs = outputs;
    tx->data.num_outputs = num_outputs;

    /* Pledge data */
    if (tb->goalId) {
        tx->data.has_pledge = 1;
        tx->data.pledge.goalId = strdup(tb->goalId);
        tx->data.pledge.goalAddress = strdup(tb->goalAddress ? tb->goalAddress : "");
        tx->data.pledge.goalAmount = tb->goalAmount;
    }

    /* Compute the hash */
    transaction_compute_hash(tx);

    return tx;
}

/* ---------------------------------------------------------------------------
 * txbuilder_free
 * Free the builder and all owned memory.
 * ------------------------------------------------------------------------- */
void txbuilder_free(TxBuilder *tb) {
    if (!tb) return;

    free(tb->utxos);
    free(tb->outputAddress);
    free(tb->changeAddress);
    free(tb->secretKey);
    free(tb->goalId);
    free(tb->goalAddress);

    free(tb);
}
