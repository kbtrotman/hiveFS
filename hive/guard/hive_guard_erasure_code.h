/**
 * HiveFS
 *
 * Hive Mind Filesystem
 * By K. B. Trotman
 * License: GNU GPL as of 2023
 *
 */

#pragma once

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <inttypes.h>

#include <liberasurecode/erasurecode.h>

#include "../../hifs_shared_defs.h"

#define HIFS_SHARDS_PER_NODE 1  /* one shard per node until we have more ability in setup gui */

struct HifsEstripeLocations {
    uint32_t storage_node_id;
    uint32_t shard_id;
    uint64_t estripe_id;
    uint64_t block_offset;
};

struct RaftPutBlock;

/* ======================= Internal helpers ======================= */

/* Resolve eligible cluster nodes; returns a negative error when placement
 * or persistent fragment-handle allocation fails. */
int hifs_ec_choose_placement(uint64_t volume_id,
                              uint64_t block_no,
                              uint32_t placement_epoch,
                              struct HifsEstripeLocations out_stripes[HIFS_EC_STRIPES]);

void hifs_compute_stripe_id(uint64_t volume_id,
                            uint64_t block_no,
                            uint32_t placement_epoch,
                            uint8_t out[HIFS_STRIPE_ID_SIZE]);

/* Persistent numeric fragment handle, separate from the SHA-256 placement ID.
 * Returns zero if allocation fails. */
uint64_t hifs_alloc_estripe_id(void);

/* Send one stripe to a storage node, get back its block_offset on that node */
int hifs_send_stripe_to_node(uint32_t storage_node_id,
                             uint32_t shard_id,
                             uint64_t estripe_id,
                             const uint8_t *data,
                             uint32_t len,
                             uint64_t *out_block_offset);

/* Submit the Raft command (this calls cowsql/raft) */
int hifs_raft_submit_put_block(const struct RaftPutBlock *cmd);
