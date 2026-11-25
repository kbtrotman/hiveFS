#include "hive_guard_consensus.h"
#include <inttypes.h>
void hg_consensus_event(const char *phase, uint64_t index, uint64_t stored,
                        uint64_t committed, uint64_t applied)
{
    fprintf(stderr, "raft phase=%s index=%"PRIu64" stored=%"PRIu64
            " committed=%"PRIu64" applied=%"PRIu64"\n",
            phase, index, stored, committed, applied);
}
