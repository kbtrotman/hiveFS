#pragma once
#include "hive_guard_config.h"
#include <raft/uv.h>
/* Adds a versioned group-membership preface after libraft's TCP handshake.
 * Consensus/log framing remains entirely owned by the installed libraft. */
void hg_raft_transport_install(struct raft_uv_transport *transport, uv_loop_t *loop,
                              const struct hg_runtime_config *cfg,const uint8_t digest[32]);
