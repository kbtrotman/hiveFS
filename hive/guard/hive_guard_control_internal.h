/* Internal bounded control dispatch. No raw KV or logical-allocation RPC. */
#pragma once
#include "hive_guard_config.h"
#include <stddef.h>
void hg_guard_control_request(const struct hg_runtime_config *,const char *,size_t,char response[4096]);
