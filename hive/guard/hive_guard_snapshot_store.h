/* Portable authoritative records only. No filesystem-snapshot or SQL ownership. */
#pragma once
#include "hive_guard_txn.h"
#define HG_SNAPSHOT_MAX_BYTES (32u*1024u*1024u)
#define HG_SNAPSHOT_MAX_RECORDS 131072u
#define HG_SNAPSHOT_HEADER 88u
struct hg_snapshot_record { const uint8_t *key,*value; size_t key_length,length; };
struct hg_snapshot_view {
    struct hg_meta_position checkpoint,metadata;
    uint64_t cluster;
    uint8_t group[32];
    struct hg_snapshot_record *records;
    size_t count;
};
/* 1 replicated, 0 validated local physical, negative unknown/malformed. */
int hg_snapshot_record_class(const void *key,size_t key_length,const void *value,size_t length,uint64_t cluster);
/* A decoded view borrows the input byte buffer; close frees only its record
 * index. Keep the input alive and immutable until installation/validation ends. */
int hg_snapshot_decode(const void *bytes,size_t length,uint64_t cluster,const uint8_t group[32],struct hg_snapshot_view *out);
void hg_snapshot_view_close(struct hg_snapshot_view *view);
/* Validate a consistent complete local state at startup/recovery boundaries.
 * Does not restore/repair anything. Requires store_open/install control-chain
 * validation; captures HGFS and allocation authorities at one sequence. Valid
 * no-HGFS Stage 0 history may exceed checkpoint limits without blocking reopen. */
int hg_snapshot_validate_store(uint64_t cluster);
int hg_snapshot_export(uint64_t cluster,const uint8_t group[32],struct hg_meta_position checkpoint,uint8_t **bytes,size_t *length);
/* Verify a checkpoint's prefix against a later local state before skipping restore. */
int hg_snapshot_store_matches(const struct hg_snapshot_view *view,bool prefix_only);
/* Entire replicated replacement is one sync WAL batch; validated local data stays. */
int hg_snapshot_install(const struct hg_snapshot_view *view);
