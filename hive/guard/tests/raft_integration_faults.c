/* Link-time fault injection for real-library integration tests only. This file
 * is outside the daemon source glob; no fault environment is read in production. */
#include "../hive_guard_consensus.h"
#include "../hive_guard_kv_internal.h"
#include <rocksdb/c.h>
#include <signal.h>
#include <unistd.h>
static bool armed;
void __real_hg_consensus_event(const char *, uint64_t, uint64_t, uint64_t, uint64_t);
void __wrap_hg_consensus_event(const char *phase, uint64_t index, uint64_t stored,
                              uint64_t committed, uint64_t applied)
{
    __real_hg_consensus_event(phase,index,stored,committed,applied);
    if (!strcmp(phase,"before_proposal")) armed = true;
    const char *fail = getenv("HG_TEST_CRASH_PHASE");
    if (armed && fail && !strcmp(phase,fail)) {
        fprintf(stderr,"TEST kill at %s\n",phase); fflush(stderr); kill(getpid(),SIGKILL);
    }
}
void __real_rocksdb_write(rocksdb_t *, const rocksdb_writeoptions_t *, rocksdb_writebatch_t *, char **);
void __wrap_rocksdb_write(rocksdb_t *db, const rocksdb_writeoptions_t *opt,
                          rocksdb_writebatch_t *batch, char **error)
{
    const char *fail = getenv("HG_TEST_WRITE_FAILURE");
    if (armed && fail && hg_kv_metadata_state() == HG_KV_META_READY) {
        if (!strcmp(fail,"after")) __real_rocksdb_write(db,opt,batch,error);
        if (!*error) *error = strdup("injected uncertain RocksDB write outcome");
        return;
    }
    __real_rocksdb_write(db,opt,batch,error);
}
