/* Actual existing snapshot classifier must reject every new codec family.
 * No database is opened and no record is installed. */
#include "hive_guard_fs_codec.h"
#include "hive_guard_snapshot_store.h"
#include "fs_codec_vectors.h"
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
static size_t unhex(const char *s, uint8_t *out)
{
    size_t n=strlen(s);assert(n%2==0);
    for(size_t i=0;i<n/2;++i){unsigned v;assert(sscanf(s+2*i,"%2x",&v)==1);out[i]=(uint8_t)v;}
    return n/2;
}
int main(void)
{
    for(size_t i=0;i<7;++i) {
        uint8_t key[HG_FS_MAX_KEY],value[HG_FS_MAX_VALUE];
        size_t kn=unhex(golden_keys[i],key),vn=unhex(golden_values[i],value);
        struct hg_fs_record out;assert(!hg_fs_record_decode(key,kn,value,vn,&out));
        assert(hg_snapshot_record_class(key,kn,value,vn,1)==-EOPNOTSUPP);
    }
    puts("PASS all five foundational codec families remain rejected by the actual managed snapshot classifier; no store opened");
    return 0;
}
