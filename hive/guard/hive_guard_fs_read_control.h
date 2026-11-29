/* Private administrative frontend; no external filesystem protocol. */
#pragma once
#include "hive_guard_config.h"
#include "../common/hive_common_config.h"
#include "hive_guard_fs_read.h"
bool hg_fs_read_control_operation(const char *);
int hg_fs_read_control_request(const struct hg_runtime_config *,const struct hive_config_value *,char [HG_FS_READ_RESPONSE]);
int hg_fs_read_response(const struct hg_fs_read_request *,const struct hg_fs_read_result *,char [HG_FS_READ_RESPONSE]);
