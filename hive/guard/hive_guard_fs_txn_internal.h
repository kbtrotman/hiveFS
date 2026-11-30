/* Narrow typed substrate inside the existing transaction mutex/batch. No RPC. */
#pragma once
#include "hive_guard_txn.h"
#include "hive_guard_fs_codec.h"
/* Typed gets cover approved families. Root create stays restricted to volume,
 * reserved-root inode and anchor. Positive return is a staged business conflict. */
int hg_meta_txn_fs_get(struct hg_meta_txn *,const struct hg_fs_key *,struct hg_fs_record *);
int hg_meta_txn_fs_create(struct hg_meta_txn *,const struct hg_fs_record *);

/* Complete ordinary create: constructs inode/dentry/alias and only the prescribed
 * parent update. Never a generic typed overwrite. Expected parent must match. */
int hg_meta_txn_fs_create_child(struct hg_meta_txn *,const struct hg_fs_inode *parent,
    const struct hg_fs_inode *child,const struct hg_fs_name *,struct hg_fs_time created);

struct RaftFsAttrTxn;
/* Attribute-only replacement, preserving all immutable/type payload fields. */
int hg_meta_txn_fs_setattr(struct hg_meta_txn *,const struct hg_fs_inode *,const struct RaftFsAttrTxn *,bool *,uint64_t *);

/* One-prefix existence probe, before any namespace staging. No general iterator. */
int hg_meta_txn_fs_first_child(struct hg_meta_txn *,struct hg_fs_oid,struct hg_fs_record *);
struct RaftCmd;struct hg_fs_namespace_result;
/* Full command only; no independent typed relationship erase/overwrite API. */
int hg_meta_txn_fs_namespace(struct hg_meta_txn *,const struct RaftCmd *,struct hg_fs_namespace_result *);
