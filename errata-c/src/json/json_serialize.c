#include "json/json_serialize.h"
#include "blockchain/transaction.h"
#include "blockchain/block.h"
#include "crypto/crypto_util.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <inttypes.h>

void json_append_string(StrBuilder *sb, const char *s) {
    sb_append_char(sb, '"');
    if (s) {
        for (const char *p = s; *p; p++) {
            switch (*p) {
                case '"':  sb_append(sb, "\\\""); break;
                case '\\': sb_append(sb, "\\\\"); break;
                case '\b': sb_append(sb, "\\b"); break;
                case '\f': sb_append(sb, "\\f"); break;
                case '\n': sb_append(sb, "\\n"); break;
                case '\r': sb_append(sb, "\\r"); break;
                case '\t': sb_append(sb, "\\t"); break;
                default:
                    if ((unsigned char)*p < 0x20) {
                        char esc[8];
                        snprintf(esc, sizeof(esc), "\\u%04x", (unsigned char)*p);
                        sb_append(sb, esc);
                    } else {
                        sb_append_char(sb, *p);
                    }
            }
        }
    }
    sb_append_char(sb, '"');
}

void json_append_int64(StrBuilder *sb, int64_t val) {
    char buf[32];
    format_int64(val, buf, sizeof(buf));
    sb_append(sb, buf);
}

void json_append_number(StrBuilder *sb, double val) {
    char buf[64];
    format_js_number(val, buf, sizeof(buf));
    sb_append(sb, buf);
}

static void serialize_tx_input(StrBuilder *sb, const TxInput *inp) {
    sb_append(sb, "{\"transaction\":");
    json_append_string(sb, inp->transaction);
    sb_append(sb, ",\"index\":");
    json_append_int64(sb, inp->index);
    sb_append(sb, ",\"amount\":");
    json_append_int64(sb, inp->amount);
    sb_append(sb, ",\"address\":");
    json_append_string(sb, inp->address);
    sb_append(sb, ",\"signature\":");
    json_append_string(sb, inp->signature);
    sb_append_char(sb, '}');
}

static void serialize_tx_output(StrBuilder *sb, const TxOutput *out) {
    sb_append(sb, "{\"amount\":");
    json_append_int64(sb, out->amount);
    sb_append(sb, ",\"address\":");
    json_append_string(sb, out->address);
    sb_append_char(sb, '}');
}

static void serialize_pledge_data(StrBuilder *sb, const PledgeData *p) {
    sb_append(sb, "{\"goalId\":");
    json_append_string(sb, p->goalId);
    sb_append(sb, ",\"goalAddress\":");
    json_append_string(sb, p->goalAddress);
    sb_append(sb, ",\"goalAmount\":");
    json_append_int64(sb, p->goalAmount);
    sb_append_char(sb, '}');
}

static void serialize_tx_data_sb(StrBuilder *sb, const TxData *data) {
    sb_append(sb, "{\"inputs\":[");
    for (int i = 0; i < data->num_inputs; i++) {
        if (i > 0) sb_append_char(sb, ',');
        serialize_tx_input(sb, &data->inputs[i]);
    }
    sb_append(sb, "],\"outputs\":[");
    for (int i = 0; i < data->num_outputs; i++) {
        if (i > 0) sb_append_char(sb, ',');
        serialize_tx_output(sb, &data->outputs[i]);
    }
    sb_append_char(sb, ']');
    if (data->has_pledge) {
        sb_append(sb, ",\"pledge\":");
        serialize_pledge_data(sb, &data->pledge);
    }
    sb_append_char(sb, '}');
}

char *json_serialize_tx_data(const TxData *data) {
    StrBuilder sb;
    sb_init(&sb);
    serialize_tx_data_sb(&sb, data);
    return sb_finish(&sb);
}

static void serialize_transaction_sb(StrBuilder *sb, const Transaction *tx) {
    sb_append(sb, "{\"id\":");
    json_append_string(sb, tx->id);
    sb_append(sb, ",\"hash\":");
    if (tx->hash[0] == '\0') {
        sb_append(sb, "null");
    } else {
        json_append_string(sb, tx->hash);
    }
    sb_append(sb, ",\"type\":");
    json_append_string(sb, tx->type);
    sb_append(sb, ",\"data\":");
    serialize_tx_data_sb(sb, &tx->data);
    sb_append_char(sb, '}');
}

char *json_serialize_transaction(const Transaction *tx) {
    StrBuilder sb;
    sb_init(&sb);
    serialize_transaction_sb(&sb, tx);
    return sb_finish(&sb);
}

char *json_serialize_transactions(Transaction **txs, int count) {
    StrBuilder sb;
    sb_init(&sb);
    sb_append_char(&sb, '[');
    for (int i = 0; i < count; i++) {
        if (i > 0) sb_append_char(&sb, ',');
        serialize_transaction_sb(&sb, txs[i]);
    }
    sb_append_char(&sb, ']');
    return sb_finish(&sb);
}

static void serialize_block_sb(StrBuilder *sb, const Block *block) {
    sb_append(sb, "{\"index\":");
    json_append_int64(sb, block->index);
    if (block->index > 0) {
        /* Non-genesis blocks have nonce before previousHash in JSON output */
        sb_append(sb, ",\"nonce\":");
        json_append_int64(sb, block->nonce);
    }
    sb_append(sb, ",\"previousHash\":");
    json_append_string(sb, block->previousHash);
    sb_append(sb, ",\"timestamp\":");
    json_append_number(sb, block->timestamp);
    if (block->index == 0) {
        sb_append(sb, ",\"nonce\":");
        json_append_int64(sb, block->nonce);
    }
    sb_append(sb, ",\"transactions\":[");
    for (int i = 0; i < block->num_transactions; i++) {
        if (i > 0) sb_append_char(sb, ',');
        serialize_transaction_sb(sb, block->transactions[i]);
    }
    sb_append(sb, "],\"hash\":");
    json_append_string(sb, block->hash);
    sb_append_char(sb, '}');
}

char *json_serialize_block(const Block *block) {
    StrBuilder sb;
    sb_init(&sb);
    serialize_block_sb(&sb, block);
    return sb_finish(&sb);
}

char *json_serialize_blocks(Block **blocks, int count) {
    StrBuilder sb;
    sb_init(&sb);
    sb_append_char(&sb, '[');
    for (int i = 0; i < count; i++) {
        if (i > 0) sb_append_char(&sb, ',');
        serialize_block_sb(&sb, blocks[i]);
    }
    sb_append_char(&sb, ']');
    return sb_finish(&sb);
}

char *json_serialize_tx_input_for_hash(const char *transaction, int index, const char *address) {
    StrBuilder sb;
    sb_init(&sb);
    sb_append(&sb, "{\"transaction\":");
    json_append_string(&sb, transaction);
    sb_append(&sb, ",\"index\":");
    json_append_int64(&sb, index);
    sb_append(&sb, ",\"address\":");
    json_append_string(&sb, address);
    sb_append_char(&sb, '}');
    return sb_finish(&sb);
}
