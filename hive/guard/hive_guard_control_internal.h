/* Internal bounded control dispatch. No raw KV or logical-allocation RPC. */
#pragma once
#include "hive_guard_config.h"
#include <stddef.h>
void hg_guard_control_request(const struct hg_runtime_config *,const char *,size_t,char response[4096]);

#define HG_CONTROL_LARGE_FRAME 12288u
#define HG_CONTROL_LARGE_RESPONSE (HG_CONTROL_LARGE_FRAME+1u)
/* Explicit high-bit frame extension; only special create/readlink are admitted. */
void hg_guard_control_large_request(const struct hg_runtime_config *,const char *,size_t,char response[HG_CONTROL_LARGE_RESPONSE]);
