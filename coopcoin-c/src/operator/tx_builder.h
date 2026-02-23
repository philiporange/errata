#ifndef ERRATA_TX_BUILDER_H
#define ERRATA_TX_BUILDER_H

#include "blockchain/blockchain.h"
#include "blockchain/transaction.h"
#include <stdint.h>

typedef struct {
    UTXO *utxos;
    int num_utxos;
    char *outputAddress;
    int64_t totalAmount;
    char *changeAddress;
    int64_t feeAmount;
    char *secretKey;
    char *goalId;
    char *goalAddress;
    int64_t goalAmount;
} TxBuilder;

/* Create a new transaction builder (all fields zeroed/NULL) */
TxBuilder *txbuilder_create(void);

/* Set the list of UTXOs to spend from (copies the array) */
void txbuilder_from(TxBuilder *tb, UTXO *utxos, int count);

/* Set the destination address and amount */
void txbuilder_to(TxBuilder *tb, const char *address, int64_t amount);

/* Set the change address */
void txbuilder_change(TxBuilder *tb, const char *address);

/* Set the fee amount */
void txbuilder_fee(TxBuilder *tb, int64_t amount);

/* Set the signing secret key (hex string) */
void txbuilder_sign(TxBuilder *tb, const char *secretKey);

/* Set pledge data */
void txbuilder_pledge(TxBuilder *tb, const char *goalId, const char *goalAddr, int64_t goalAmount);

/* Build the transaction. Caller owns the returned Transaction. */
Transaction *txbuilder_build(TxBuilder *tb);

/* Free the builder and all owned memory */
void txbuilder_free(TxBuilder *tb);

#endif
