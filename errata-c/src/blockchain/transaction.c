#include "blockchain/transaction.h"
#include "json/json_serialize.h"
#include "crypto/crypto_util.h"
#include "crypto/crypto_eddsa.h"
#include "config.h"
#include "cJSON.h"

#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <inttypes.h>

/* ---------------------------------------------------------------------------
 * transaction_compute_hash
 * hash = SHA256(id + type + JSON.stringify(data))
 * ------------------------------------------------------------------------- */
void transaction_compute_hash(Transaction *tx) {
    char *data_json = json_serialize_tx_data(&tx->data);

    /* Build: id + type + data_json */
    size_t id_len   = strlen(tx->id);
    size_t type_len = strlen(tx->type);
    size_t data_len = strlen(data_json);
    size_t total    = id_len + type_len + data_len;

    char *buf = malloc(total + 1);
    memcpy(buf, tx->id, id_len);
    memcpy(buf + id_len, tx->type, type_len);
    memcpy(buf + id_len + type_len, data_json, data_len);
    buf[total] = '\0';

    crypto_sha256_hex(buf, total, tx->hash);

    free(data_json);
    free(buf);
}

/* ---------------------------------------------------------------------------
 * transaction_from_json
 * Parse a cJSON object into a Transaction, then recompute the hash.
 * ------------------------------------------------------------------------- */
Transaction *transaction_from_json(const cJSON *json) {
    if (!json) return NULL;

    Transaction *tx = calloc(1, sizeof(Transaction));
    if (!tx) return NULL;

    /* id */
    cJSON *j_id = cJSON_GetObjectItem(json, "id");
    if (j_id && cJSON_IsString(j_id)) {
        strncpy(tx->id, j_id->valuestring, sizeof(tx->id) - 1);
        tx->id[sizeof(tx->id) - 1] = '\0';
    }

    /* type */
    cJSON *j_type = cJSON_GetObjectItem(json, "type");
    if (j_type && cJSON_IsString(j_type)) {
        strncpy(tx->type, j_type->valuestring, sizeof(tx->type) - 1);
        tx->type[sizeof(tx->type) - 1] = '\0';
    }

    /* data */
    cJSON *j_data = cJSON_GetObjectItem(json, "data");
    if (j_data) {
        /* inputs */
        cJSON *j_inputs = cJSON_GetObjectItem(j_data, "inputs");
        if (j_inputs) {
            int n = cJSON_GetArraySize(j_inputs);
            tx->data.num_inputs = n;
            if (n > 0) {
                tx->data.inputs = calloc(n, sizeof(TxInput));
                for (int i = 0; i < n; i++) {
                    cJSON *item = cJSON_GetArrayItem(j_inputs, i);
                    TxInput *inp = &tx->data.inputs[i];

                    cJSON *j_txn = cJSON_GetObjectItem(item, "transaction");
                    if (j_txn && cJSON_IsString(j_txn))
                        inp->transaction = strdup(j_txn->valuestring);
                    else
                        inp->transaction = strdup("");

                    cJSON *j_idx = cJSON_GetObjectItem(item, "index");
                    if (j_idx && cJSON_IsNumber(j_idx))
                        inp->index = j_idx->valueint;

                    cJSON *j_amt = cJSON_GetObjectItem(item, "amount");
                    if (j_amt && cJSON_IsNumber(j_amt))
                        inp->amount = (int64_t)j_amt->valuedouble;

                    cJSON *j_addr = cJSON_GetObjectItem(item, "address");
                    if (j_addr && cJSON_IsString(j_addr))
                        inp->address = strdup(j_addr->valuestring);
                    else
                        inp->address = strdup("");

                    cJSON *j_sig = cJSON_GetObjectItem(item, "signature");
                    if (j_sig && cJSON_IsString(j_sig))
                        inp->signature = strdup(j_sig->valuestring);
                    else
                        inp->signature = strdup("");
                }
            }
        }

        /* outputs */
        cJSON *j_outputs = cJSON_GetObjectItem(j_data, "outputs");
        if (j_outputs) {
            int n = cJSON_GetArraySize(j_outputs);
            tx->data.num_outputs = n;
            if (n > 0) {
                tx->data.outputs = calloc(n, sizeof(TxOutput));
                for (int i = 0; i < n; i++) {
                    cJSON *item = cJSON_GetArrayItem(j_outputs, i);
                    TxOutput *out = &tx->data.outputs[i];

                    cJSON *j_amt = cJSON_GetObjectItem(item, "amount");
                    if (j_amt && cJSON_IsNumber(j_amt))
                        out->amount = (int64_t)j_amt->valuedouble;

                    cJSON *j_addr = cJSON_GetObjectItem(item, "address");
                    if (j_addr && cJSON_IsString(j_addr))
                        out->address = strdup(j_addr->valuestring);
                    else
                        out->address = strdup("");
                }
            }
        }

        /* pledge (optional) */
        cJSON *j_pledge = cJSON_GetObjectItem(j_data, "pledge");
        if (j_pledge && !cJSON_IsNull(j_pledge)) {
            tx->data.has_pledge = 1;

            cJSON *j_gid = cJSON_GetObjectItem(j_pledge, "goalId");
            if (j_gid && cJSON_IsString(j_gid))
                tx->data.pledge.goalId = strdup(j_gid->valuestring);
            else
                tx->data.pledge.goalId = strdup("");

            cJSON *j_gaddr = cJSON_GetObjectItem(j_pledge, "goalAddress");
            if (j_gaddr && cJSON_IsString(j_gaddr))
                tx->data.pledge.goalAddress = strdup(j_gaddr->valuestring);
            else
                tx->data.pledge.goalAddress = strdup("");

            cJSON *j_gamt = cJSON_GetObjectItem(j_pledge, "goalAmount");
            if (j_gamt && cJSON_IsNumber(j_gamt))
                tx->data.pledge.goalAmount = (int64_t)j_gamt->valuedouble;
        }
    }

    /* Always (re)compute the hash, matching JS: transaction.hash = transaction.toHash() */
    transaction_compute_hash(tx);

    return tx;
}

/* ---------------------------------------------------------------------------
 * transaction_check
 * Validate the transaction: hash integrity, signature verification, and
 * pledge-specific rules.
 * Returns 1 on success, 0 on failure (with message in err_buf).
 * ------------------------------------------------------------------------- */
int transaction_check(const Transaction *tx, char *err_buf, size_t err_size) {
    if (!tx) {
        if (err_buf) snprintf(err_buf, err_size, "Transaction is NULL");
        return 0;
    }

    /* Verify hash matches computed hash */
    Transaction tmp;
    memcpy(&tmp, tx, sizeof(Transaction));
    transaction_compute_hash(&tmp);

    if (strcmp(tmp.hash, tx->hash) != 0) {
        if (err_buf)
            snprintf(err_buf, err_size,
                     "Invalid transaction hash '%s' (expected '%s')",
                     tx->hash, tmp.hash);
        return 0;
    }

    /* Verify each input's Ed25519 signature */
    for (int i = 0; i < tx->data.num_inputs; i++) {
        const TxInput *inp = &tx->data.inputs[i];

        /* Build the message that was signed:
         * hash = SHA256(JSON.stringify({transaction, index, address})) */
        char *input_json = json_serialize_tx_input_for_hash(
            inp->transaction, inp->index, inp->address);
        char msg_hash[65];
        crypto_sha256_hex(input_json, strlen(input_json), msg_hash);
        free(input_json);

        /* Verify: address is the public key, signature is the Ed25519 sig */
        if (!eddsa_verify_signature(inp->address, inp->signature, msg_hash)) {
            if (err_buf)
                snprintf(err_buf, err_size,
                         "Invalid input signature for input %d (address: %.16s...)",
                         i, inp->address);
            return 0;
        }
    }

    /* Pledge-type specific checks */
    if (strcmp(tx->type, "pledge") == 0) {
        /* Sum inputs */
        int64_t input_sum = 0;
        for (int i = 0; i < tx->data.num_inputs; i++)
            input_sum += tx->data.inputs[i].amount;

        /* Sum outputs and check for negatives */
        int64_t output_sum = 0;
        for (int i = 0; i < tx->data.num_outputs; i++) {
            if (tx->data.outputs[i].amount < 0) {
                if (err_buf)
                    snprintf(err_buf, err_size,
                             "Negative output amount at index %d", i);
                return 0;
            }
            output_sum += tx->data.outputs[i].amount;
        }

        /* Check: sum(inputs) >= sum(outputs) + fee */
        if (input_sum < output_sum + FEE_PER_TRANSACTION) {
            if (err_buf)
                snprintf(err_buf, err_size,
                         "Insufficient inputs: %" PRId64 " < %" PRId64 " + %" PRId64,
                         input_sum, output_sum, (int64_t)FEE_PER_TRANSACTION);
            return 0;
        }

        /* Pledge data must exist */
        if (!tx->data.has_pledge) {
            if (err_buf)
                snprintf(err_buf, err_size,
                         "Pledge transaction missing pledge data");
            return 0;
        }

        /* Pledge fields must be non-empty */
        if (!tx->data.pledge.goalId || tx->data.pledge.goalId[0] == '\0') {
            if (err_buf)
                snprintf(err_buf, err_size, "Pledge missing goalId");
            return 0;
        }
        if (!tx->data.pledge.goalAddress || tx->data.pledge.goalAddress[0] == '\0') {
            if (err_buf)
                snprintf(err_buf, err_size, "Pledge missing goalAddress");
            return 0;
        }
        if (tx->data.pledge.goalAmount <= 0) {
            if (err_buf)
                snprintf(err_buf, err_size, "Pledge goalAmount must be positive");
            return 0;
        }

        /* First output must go to goalAddress */
        if (tx->data.num_outputs < 1 ||
            strcmp(tx->data.outputs[0].address, tx->data.pledge.goalAddress) != 0) {
            if (err_buf)
                snprintf(err_buf, err_size,
                         "First output must go to pledge goalAddress");
            return 0;
        }
    }

    /* Regular transaction checks */
    if (strcmp(tx->type, "regular") == 0) {
        /* Sum inputs */
        int64_t input_sum = 0;
        for (int i = 0; i < tx->data.num_inputs; i++)
            input_sum += tx->data.inputs[i].amount;

        /* Sum outputs and check for negatives */
        int64_t output_sum = 0;
        for (int i = 0; i < tx->data.num_outputs; i++) {
            if (tx->data.outputs[i].amount < 0) {
                if (err_buf)
                    snprintf(err_buf, err_size,
                             "Negative output amount at index %d", i);
                return 0;
            }
            output_sum += tx->data.outputs[i].amount;
        }

        /* Check: sum(inputs) >= sum(outputs) + fee */
        if (input_sum < output_sum + FEE_PER_TRANSACTION) {
            if (err_buf)
                snprintf(err_buf, err_size,
                         "Insufficient inputs: %" PRId64 " < %" PRId64 " + %" PRId64,
                         input_sum, output_sum, (int64_t)FEE_PER_TRANSACTION);
            return 0;
        }
    }

    return 1;
}

/* ---------------------------------------------------------------------------
 * transaction_free
 * Free all dynamically allocated memory owned by the transaction.
 * ------------------------------------------------------------------------- */
void transaction_free(Transaction *tx) {
    if (!tx) return;

    /* Free inputs */
    for (int i = 0; i < tx->data.num_inputs; i++) {
        free(tx->data.inputs[i].transaction);
        free(tx->data.inputs[i].address);
        free(tx->data.inputs[i].signature);
    }
    free(tx->data.inputs);

    /* Free outputs */
    for (int i = 0; i < tx->data.num_outputs; i++) {
        free(tx->data.outputs[i].address);
    }
    free(tx->data.outputs);

    /* Free pledge data */
    if (tx->data.has_pledge) {
        free(tx->data.pledge.goalId);
        free(tx->data.pledge.goalAddress);
    }

    free(tx);
}

/* ---------------------------------------------------------------------------
 * transaction_clone
 * Deep copy a transaction. Caller owns the returned pointer.
 * ------------------------------------------------------------------------- */
Transaction *transaction_clone(const Transaction *tx) {
    if (!tx) return NULL;

    Transaction *clone = calloc(1, sizeof(Transaction));
    if (!clone) return NULL;

    /* Copy fixed-size fields */
    memcpy(clone->id, tx->id, sizeof(clone->id));
    memcpy(clone->hash, tx->hash, sizeof(clone->hash));
    memcpy(clone->type, tx->type, sizeof(clone->type));

    /* Deep copy inputs */
    clone->data.num_inputs = tx->data.num_inputs;
    if (tx->data.num_inputs > 0) {
        clone->data.inputs = calloc(tx->data.num_inputs, sizeof(TxInput));
        for (int i = 0; i < tx->data.num_inputs; i++) {
            const TxInput *src = &tx->data.inputs[i];
            TxInput *dst = &clone->data.inputs[i];
            dst->transaction = src->transaction ? strdup(src->transaction) : NULL;
            dst->index       = src->index;
            dst->amount      = src->amount;
            dst->address     = src->address ? strdup(src->address) : NULL;
            dst->signature   = src->signature ? strdup(src->signature) : NULL;
        }
    }

    /* Deep copy outputs */
    clone->data.num_outputs = tx->data.num_outputs;
    if (tx->data.num_outputs > 0) {
        clone->data.outputs = calloc(tx->data.num_outputs, sizeof(TxOutput));
        for (int i = 0; i < tx->data.num_outputs; i++) {
            const TxOutput *src = &tx->data.outputs[i];
            TxOutput *dst = &clone->data.outputs[i];
            dst->amount  = src->amount;
            dst->address = src->address ? strdup(src->address) : NULL;
        }
    }

    /* Deep copy pledge */
    clone->data.has_pledge = tx->data.has_pledge;
    if (tx->data.has_pledge) {
        clone->data.pledge.goalId =
            tx->data.pledge.goalId ? strdup(tx->data.pledge.goalId) : NULL;
        clone->data.pledge.goalAddress =
            tx->data.pledge.goalAddress ? strdup(tx->data.pledge.goalAddress) : NULL;
        clone->data.pledge.goalAmount = tx->data.pledge.goalAmount;
    }

    return clone;
}
