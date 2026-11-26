/* Typed deterministic metadata staging, invoked only after real Raft commitment.
 * There is no external/raw-key transaction or direct-apply service here. */
#pragma once
#include "hive_guard_raft.h"
#include "hive_guard_txn.h"
const char *hg_mutation_class(uint16_t opcode);
bool hg_mutation_enabled(uint16_t opcode);
bool hg_mutation_valid(const struct RaftCmd *cmd,uint64_t cluster);
size_t hg_setting_key(uint64_t cluster,const char *name,uint8_t key[80]);
int hg_mutation_begin(const struct RaftCmd *cmd,struct hg_meta_position position,
    const void *canonical,size_t length,struct hg_meta_txn **tx);
int hg_mutation_stage(const struct RaftCmd *cmd,struct hg_meta_txn *tx);
