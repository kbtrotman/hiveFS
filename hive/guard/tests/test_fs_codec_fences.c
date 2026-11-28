/* Actual existing snapshot classifier classifies supported codec families structurally; no writer enabled.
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
        uint64_t cluster=out.kind==HG_FS_ANCHOR?out.u.anchor.cluster_id:1;
        assert(hg_snapshot_record_class(key,kn,value,vn,cluster)==1);
        if(out.kind==HG_FS_ANCHOR)assert(hg_snapshot_record_class(key,kn,value,vn,cluster+1)==-EXDEV);
    }
    puts("PASS all five foundational codec families structurally classified; no store opened or writer activated");
    return 0;
}
