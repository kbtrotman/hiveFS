#include "hive_guard_allocation.h"
#include <errno.h>
#include <string.h>
static void put(uint8_t *p,uint64_t x)
{for(unsigned i=0;i<8;++i)p[i]=x>>(56-8*i);}
static uint64_t get(const uint8_t *p)
{uint64_t x=0;for(unsigned i=0;i<8;++i)x=x<<8|p[i];return x;}
int hg_allocation_name(const struct hg_allocation_scope *s,uint8_t name[HG_ALLOCATION_NAME_SIZE])
{
    if(!s || !name || !s->cluster_id || (s->kind!=HG_ALLOC_VOLUME && s->kind!=HG_ALLOC_INODE) ||
       (s->kind==HG_ALLOC_VOLUME ? s->origin_volume_id!=0:s->origin_volume_id==0))return -EINVAL;
    memcpy(name,"HGAC\0\1",6);name[6]=s->kind;name[7]=0;
    put(name+8,s->cluster_id);put(name+16,s->origin_volume_id);return 0;
}
int hg_allocation_name_validate(const void *bytes,size_t length,uint64_t minimum,uint64_t maximum,uint64_t cluster)
{
    if(!bytes)return -EINVAL;
    const uint8_t *p=bytes;
    if(length<4 || memcmp(p,"HGAC",4))return 0;
    if(length!=HG_ALLOCATION_NAME_SIZE || p[4]!=0 || p[5]!=1 || p[7])return -EPROTONOSUPPORT;
    struct hg_allocation_scope s={p[6],get(p+8),get(p+16)};uint8_t name[HG_ALLOCATION_NAME_SIZE];
    if(hg_allocation_name(&s,name) || (cluster && s.cluster_id!=cluster))return -EBADMSG;
    return minimum==(s.kind==HG_ALLOC_VOLUME?1u:12u) && maximum==UINT64_MAX?0:-EBADMSG;
}
int hg_allocation_reserve(struct hg_meta_txn *tx,const struct hg_allocation_scope *scope,uint64_t count,struct hg_allocation_range *out)
{
    if(!out)return -EINVAL;
    *out=(struct hg_allocation_range){0};uint8_t name[HG_ALLOCATION_NAME_SIZE];
    int rc=hg_allocation_name(scope,name);if(rc)return rc;
    uint64_t first;
    rc=hg_meta_txn_reserve_counter(tx,name,sizeof(name),scope->kind==HG_ALLOC_VOLUME?1:12,UINT64_MAX,count,&first);
    if(!rc)*out=(struct hg_allocation_range){first,count};
    return rc;
}
int hg_allocation_stage(const struct RaftAllocationTxn *cmd,struct hg_meta_txn *tx,struct hg_allocation_range *out)
{
    if(out)*out=(struct hg_allocation_range){0};
    struct hg_allocation_scope scope={cmd->kind,cmd->cluster_id,cmd->origin_volume_id};
    struct hg_allocation_range range;
    int rc=hg_allocation_reserve(tx,&scope,cmd->count,&range);
    if(rc)return rc<0?rc:0; /* deterministic exhaustion already staged */
    uint8_t result[HG_ALLOCATION_RESULT_SIZE];memcpy(result,"HGAR\0\1\0\0",8);
    put(result+8,range.first);put(result+16,range.count);
    rc=hg_meta_txn_set_result(tx,HG_META_OK,result,sizeof(result));
    if(!rc && out)*out=range;
    return rc;
}
int hg_allocation_result_decode(const void *bytes,size_t length,struct hg_allocation_range *out)
{
    if(!bytes || !out || length!=HG_ALLOCATION_RESULT_SIZE || memcmp(bytes,"HGAR\0\1\0\0",8))return -EBADMSG;
    const uint8_t *p=bytes;struct hg_allocation_range range={get(p+8),get(p+16)};
    if(!range.first || !range.count || range.count-1>UINT64_MAX-range.first)return -EBADMSG;
    *out=range;return 0;
}
