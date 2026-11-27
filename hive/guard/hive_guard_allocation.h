/* Logical reservation staging only; caller owns the authoritative transaction.
 * No independent commit, namespace create, physical allocation or public endpoint. */
#pragma once
#include "hive_guard_txn.h"
#include "hive_guard_raft.h"
#define HG_ALLOCATION_NAME_SIZE 24u
#define HG_ALLOCATION_RESULT_SIZE 24u
enum hg_allocation_kind { HG_ALLOC_VOLUME=1, HG_ALLOC_INODE=2 };
struct hg_allocation_scope { uint8_t kind; uint64_t cluster_id,origin_volume_id; };
struct hg_allocation_range { uint64_t first,count; };
int hg_allocation_name(const struct hg_allocation_scope *,uint8_t name[HG_ALLOCATION_NAME_SIZE]);
/* Non-HGAC names remain generic v1 counters. HGAC is a reserved typed namespace. */
int hg_allocation_name_validate(const void *name,size_t length,uint64_t minimum,uint64_t maximum,uint64_t cluster);
int hg_allocation_reserve(struct hg_meta_txn *,const struct hg_allocation_scope *,uint64_t count,struct hg_allocation_range *);
int hg_allocation_stage(const struct RaftAllocationTxn *,struct hg_meta_txn *,struct hg_allocation_range *);
int hg_allocation_result_decode(const void *,size_t,struct hg_allocation_range *);
