/* Linked only into allocation test guards: transport exposure only.
 * The real production codec, FSM, allocation staging and transaction are unchanged. */
#include "../hive_guard_control_internal.h"
#include "../hive_guard_consensus.h"
#include "../hive_guard_allocation.h"
#include "../hive_guard_metadata.h"
#include "../../common/hive_common_config.h"
#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
void __real_hg_guard_control_request(const struct hg_runtime_config *,const char *,size_t,char [4096]);
static const char *str(const struct hive_config_value *root,const char *key)
{const struct hive_config_value *v=hive_config_get(root,key);return v && v->type==HIVE_CONFIG_STRING?v->text:NULL;}
static bool number(const struct hive_config_value *root,const char *key,uint64_t *out)
{return hive_config_u64(hive_config_get(root,key),out)==0;}
void __wrap_hg_guard_control_request(const struct hg_runtime_config *cfg,const char *input,size_t length,char response[4096])
{
    struct hive_config_value *root=NULL;char error[128];int rc=hive_config_parse(input,length,&root,error,sizeof(error));
    const char *op=rc?NULL:str(root,"op");
    if(!op || strcmp(op,"allocation_fixture")) {hive_config_free(root);__real_hg_guard_control_request(cfg,input,length,response);return;}
    const char *id=str(root,"request_id");struct RaftCmd cmd={.op_type=HG_OP_RESERVE_IDS_INTERNAL};
    struct RaftAllocationTxn *t=&cmd.u.allocation;t->cluster_id=cfg->cluster_id;
    uint64_t kind=0,index=0;
    if(!id || !*id || strlen(id)>128 || !number(root,"kind",&kind) || kind>255 ||
       !number(root,"volume",&t->origin_volume_id) || !number(root,"count",&t->count))rc=-EINVAL;
    if(!rc){t->kind=kind;t->request_length=strlen(id);memcpy(t->request,id,t->request_length);}
    struct hg_meta_result result;struct hg_allocation_range range={0};
    if(!rc)rc=hg_consensus_submit(&cmd,&result,&index);
    if(!rc && !result.code)rc=hg_allocation_result_decode(result.data,result.length,&range);
    struct hg_consensus_status status;hg_consensus_status(&status);
    if(rc)snprintf(response,4096,"{\"status\":%d,\"leader_id\":%"PRIu64",\"outcome_unknown\":%s}",rc,status.leader_id,(rc==-EAGAIN || rc==-ETIMEDOUT)?"true":"false");
    else snprintf(response,4096,"{\"status\":0,\"outcome\":%u,\"index\":%"PRIu64",\"original_index\":%"PRIu64",\"replayed\":%s,\"first\":%"PRIu64",\"count\":%"PRIu64"}",
        result.code,index,result.original_position.index,result.replayed?"true":"false",range.first,range.count);
    hive_config_free(root);
}
