/* Shared control-record validation; caller supplies a completely ordered view. */
#pragma once
#include "hive_guard_snapshot_store.h"
int hg_meta_snapshot_controls(const struct hg_snapshot_record *records,size_t count,struct hg_meta_position position);
