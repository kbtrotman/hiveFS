/* Command transport only: never opens storage, dispatches, or mutates metadata. */
#pragma once

#include <stddef.h>
#include <stdint.h>

struct RaftCmd;

#define HG_RAFT_COMMAND_VERSION 1u
#define HG_RAFT_COMMAND_HEADER_SIZE 16u
#define HG_RAFT_COMMAND_MAX_PAYLOAD 16384u
#define HG_RAFT_COMMAND_MAX_SIZE (HG_RAFT_COMMAND_HEADER_SIZE + HG_RAFT_COMMAND_MAX_PAYLOAD)

/* All multi-byte integers are big endian. Byte arrays retain their byte order.
 * encode initializes *out=NULL,*length=0 on error. Free successful buffers with
 * free(). decode publishes *out only after the complete message is validated. */
int hg_raft_command_encode(const struct RaftCmd *cmd, uint8_t **out, size_t *length);
int hg_raft_command_decode(const void *data, size_t length, struct RaftCmd *out);
int hg_raft_command_validate(const struct RaftCmd *cmd);
const char *hg_raft_opcode_name(uint16_t opcode);

/* This gateway decodes the complete message before invoking its single handler.
 * Handler errors propagate unchanged. It provides no commit/durability promise. */
typedef int (*hg_raft_command_handler)(const struct RaftCmd *cmd, uint64_t index,
                                      void *context);
int hg_raft_command_dispatch(const void *data, size_t length, uint64_t index,
                             hg_raft_command_handler handler, void *context);
