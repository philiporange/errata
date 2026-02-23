#ifndef ERRATA_JSON_SERIALIZE_H
#define ERRATA_JSON_SERIALIZE_H

#include "util/strbuilder.h"
#include "blockchain/block.h"
#include <stdint.h>

/*
 * JS-compatible JSON serialization.
 * These functions produce byte-for-byte identical output to JSON.stringify()
 * with the exact key ordering from the JavaScript implementation.
 */

/* Serialize a transaction's data field for hashing: {"inputs":[...],"outputs":[...],"pledge":{...}} */
char *json_serialize_tx_data(const TxData *data);

/* Serialize a single transaction for inclusion in block JSON */
char *json_serialize_transaction(const struct Transaction *tx);

/* Serialize transactions array */
char *json_serialize_transactions(struct Transaction **txs, int count);

/* Serialize a block for JSON output */
char *json_serialize_block(const struct Block *block);

/* Serialize all blocks array */
char *json_serialize_blocks(struct Block **blocks, int count);

/* Serialize an input for hash verification: {"transaction":"...","index":N,"address":"..."} */
char *json_serialize_tx_input_for_hash(const char *transaction, int index, const char *address);

/* JSON-escape a string and append to sb (adds quotes) */
void json_append_string(StrBuilder *sb, const char *s);

/* Append an integer (no quotes) */
void json_append_int64(StrBuilder *sb, int64_t val);

/* Append a JS-compatible number (for timestamps) */
void json_append_number(StrBuilder *sb, double val);

#endif
