#include "hive_guard_fs_namespace_control.h"
#include "hive_guard_fs_namespace.h"
#include "hive_guard_consensus.h"
#include <errno.h>
#include <inttypes.h>
static const char *string(const struct hive_config_value *root,const char *name)
{const struct hive_config_value *v=hive_config_get(root,name);return v && v->type==HIVE_CONFIG_STRING?v->text:NULL;}
static int number(const struct hive_config_value *root,const char *name,uint64_t *out)
{const struct hive_config_value *v=hive_config_get(root,name);return v && v->type==HIVE_CONFIG_NUMBER && !hive_config_u64(v,out)?0:-EINVAL;}
static int oid(const struct hive_config_value *root,const char *v,const char *i,struct hg_fs_oid *out)
{return number(root,v,&out->origin_volume_id) || number(root,i,&out->inode_id)?-EINVAL:0;}
static int name(const struct hive_config_value *root,const char *key,struct hg_fs_name *out)
{
    const char *text=string(root,key);if(!text || !*text || strlen(text)%2 || strlen(text)>2*HG_FS_NAME_MAX)return -EINVAL;
    out->length=strlen(text)/2;
    for(unsigned i=0;i<out->length;++i){char pair[3]={text[2*i],text[2*i+1],0};if(strspn(pair,"0123456789abcdefABCDEF")!=2)return -EINVAL;out->bytes[i]=strtoul(pair,NULL,16);}
    return hg_fs_name_validate(out);
}
static int time_input(const struct hive_config_value *root,struct hg_fs_time *out)
{
    const struct hive_config_value *v=hive_config_get(root,"changed_seconds");uint64_t n;
    if(!v || v->type!=HIVE_CONFIG_NUMBER || !v->text || !*v->text)return -EINVAL;
    const char *digits=v->text+(*v->text=='-');if(!*digits || strspn(digits,"0123456789")!=strlen(digits))return -EINVAL;
    errno=0;char *end;long long sec=strtoll(v->text,&end,10);if(errno || *end || number(root,"changed_nanoseconds",&n) || n>=1000000000u)return -EINVAL;
    *out=(struct hg_fs_time){sec,n};return 0;
}
static int condition(const struct hive_config_value *root,const char *name,unsigned bit,uint8_t *flags,uint64_t *out)
{if(!hive_config_get(root,name))return 0;if(number(root,name,out) || !*out)return -EINVAL;*flags|=bit;return 0;}
bool hg_fs_namespace_control_operation(const char *op)
{return op && (!strcmp(op,"fs_link") || !strcmp(op,"fs_rename"));}
int hg_fs_namespace_control_request(const struct hg_runtime_config *cfg,const struct hive_config_value *root,char response[4096])
{
    if(cfg->mode!=HG_MODE_DEVELOPMENT && cfg->mode!=HG_MODE_CLUSTER_TEST)return -EOPNOTSUPP;
    const char *op=string(root,"op"),*id=string(root,"request_id");
    if(!hg_fs_namespace_control_operation(op) || !id || !*id || strlen(id)>128 || root->type!=HIVE_CONFIG_OBJECT)return -EINVAL;
    bool rename=!strcmp(op,"fs_rename");
    const char *const link_fields[]={"op","request_id","target_origin_volume_id","target_inode_id","parent_origin_volume_id","parent_inode_id","name_hex","expected_target_generation","expected_parent_generation","changed_seconds","changed_nanoseconds"};
    const char *const rename_fields[]={"op","request_id","source_parent_origin_volume_id","source_parent_inode_id","source_name_hex","destination_parent_origin_volume_id","destination_parent_inode_id","destination_name_hex","expected_source_parent_generation","expected_destination_parent_generation","expected_child_origin_volume_id","expected_child_inode_id","expected_child_generation","changed_seconds","changed_nanoseconds"};
    const char *const *fields=rename?rename_fields:link_fields;size_t count=rename?15:11;
    for(const struct hive_config_value *v=root->children;v;v=v->next){bool found=false;for(size_t i=0;i<count;++i)if(!strcmp(v->name,fields[i]))found=true;if(!found)return -EINVAL;}
    struct RaftCmd cmd={.op_type=rename?HG_OP_FS_RENAME:HG_OP_FS_LINK};int rc=0;
    if(rename) {
        struct RaftFsRenameTxn *t=&cmd.u.fs_rename;t->cluster_id=cfg->cluster_id;t->request_length=strlen(id);memcpy(t->request,id,t->request_length);
        if(oid(root,"source_parent_origin_volume_id","source_parent_inode_id",&t->source_parent) || oid(root,"destination_parent_origin_volume_id","destination_parent_inode_id",&t->destination_parent) ||
           name(root,"source_name_hex",&t->source_name) || name(root,"destination_name_hex",&t->destination_name) ||
           condition(root,"expected_source_parent_generation",1,&t->conditions,&t->expected_source_parent) || condition(root,"expected_destination_parent_generation",2,&t->conditions,&t->expected_destination_parent) ||
           condition(root,"expected_child_generation",8,&t->conditions,&t->expected_child_generation) || time_input(root,&t->changed))return -EINVAL;
        bool v=hive_config_get(root,"expected_child_origin_volume_id")!=NULL,i=hive_config_get(root,"expected_child_inode_id")!=NULL;
        if(v!=i)return -EINVAL;
        if(v){t->conditions|=4;if(oid(root,"expected_child_origin_volume_id","expected_child_inode_id",&t->expected_child))return -EINVAL;}
    } else {
        struct RaftFsLinkTxn *t=&cmd.u.fs_link;t->cluster_id=cfg->cluster_id;t->request_length=strlen(id);memcpy(t->request,id,t->request_length);
        if(oid(root,"target_origin_volume_id","target_inode_id",&t->target) || oid(root,"parent_origin_volume_id","parent_inode_id",&t->parent) || name(root,"name_hex",&t->name) ||
           condition(root,"expected_target_generation",1,&t->conditions,&t->expected_target) || condition(root,"expected_parent_generation",2,&t->conditions,&t->expected_parent) || time_input(root,&t->changed))return -EINVAL;
    }
    if(!hg_fs_namespace_valid(&cmd,cfg->cluster_id))return -EINVAL;
    struct hg_meta_result result;uint64_t index=0;rc=hg_consensus_submit(&cmd,&result,&index);if(rc)return rc;
    struct hg_fs_namespace_result r={0};if(!result.code){rc=hg_fs_namespace_result_decode(result.data,result.length,&r);if(rc)return rc;}
    snprintf(response,4096,"{\"status\":0,\"outcome\":%u,\"index\":%"PRIu64",\"original_index\":%"PRIu64",\"replayed\":%s,\"oid\":{\"origin_volume_id\":%"PRIu64",\"inode_id\":%"PRIu64"},\"generation\":%"PRIu64",\"source_parent_generation\":%"PRIu64",\"destination_parent_generation\":%"PRIu64",\"relationship_generation\":%"PRIu64",\"changed\":%s}",
        result.code,index,result.original_position.index,result.replayed?"true":"false",r.oid.origin_volume_id,r.oid.inode_id,r.generation,r.source_generation,r.destination_generation,r.relationship_generation,r.changed?"true":"false");return 0;
}
