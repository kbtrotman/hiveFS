/* Narrow typed substrate inside the existing transaction mutex/batch. No RPC. */
#pragma once
#include "hive_guard_txn.h"
#include "hive_guard_fs_codec.h"
/* Only volume, reserved root inode and anchor keys/records are accepted.
 * Positive create return is a staged deterministic absence conflict. */
int hg_meta_txn_fs_get(struct hg_meta_txn *,const struct hg_fs_key *,struct hg_fs_record *);
int hg_meta_txn_fs_create(struct hg_meta_txn *,const struct hg_fs_record *);
