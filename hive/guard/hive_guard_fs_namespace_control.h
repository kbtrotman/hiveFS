#pragma once
#include "hive_guard_config.h"
#include "../common/hive_common_config.h"
bool hg_fs_namespace_control_operation(const char *);
int hg_fs_namespace_control_request(const struct hg_runtime_config *,const struct hive_config_value *,char response[4096]);
