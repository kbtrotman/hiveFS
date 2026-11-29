/* Typed administrative JSON dispatch; Unix transport/lifecycle stays separate. */
#include "hive_guard_control_internal.h"
#include "hive_guard_consensus.h"
#include "hive_guard_metadata.h"
#include "hive_guard_fs_volume.h"
#include "hive_guard_fs_create.h"
#include "hive_guard_fs_read_control.h"
#include "hive_guard_kv.h"
#include "../common/hive_common_config.h"
#include <inttypes.h>
static const char *string(const struct hive_config_value *obj, const char *name)
{
    const struct hive_config_value *v = hive_config_get(obj, name);
    return v && v->type == HIVE_CONFIG_STRING ? v->text : NULL;
}
static void escape(char *out, const char *in)
{
    while (*in) {
        unsigned char ch = *in++;
        if (ch == '"' || ch == '\\') { *out++ = '\\'; *out++ = ch; }
        else if (ch < 32) { sprintf(out, "\\u%04x", ch); out += 6; }
        else *out++ = ch;
    }
    *out = 0;
}
static int edit_order(const void *a,const void *b)
{ return strcmp(((const struct RaftSettingEdit *)a)->key,((const struct RaftSettingEdit *)b)->key); }
static bool fields(const struct hive_config_value *object,const char *const *allowed,size_t count)
{
    if(!object || object->type!=HIVE_CONFIG_OBJECT)return false;
    for(const struct hive_config_value *v=object->children;v;v=v->next) {
        bool found=false;
        for(size_t i=0;i<count;++i)if(!strcmp(v->name,allowed[i]))found=true;
        if(!found)return false;
    }
    return true;
}
static int settings_request(const struct hg_runtime_config *cfg,const struct hive_config_value *root,struct RaftCmd *cmd)
{
    const char *const top[]={"op","request_id","edits"};
    const char *const properties[]={"key","action","value","expect","expected"};
    if(!fields(root,top,3))return -EINVAL;
    const char *id=string(root,"request_id");
    const struct hive_config_value *array=hive_config_get(root,"edits");
    if(!id || !*id || strlen(id)>128 || !array || array->type!=HIVE_CONFIG_ARRAY)return -EINVAL;
    cmd->op_type=HG_OP_SETTINGS_TXN;
    struct RaftSettingsTxn *t=&cmd->u.settings_txn;
    t->cluster_id=cfg->cluster_id;t->request_length=strlen(id);memcpy(t->request,id,t->request_length);
    for(const struct hive_config_value *v=array->children;v;v=v->next) {
        if(t->count==HG_SETTING_EDITS_MAX || !fields(v,properties,5))return -EINVAL;
        const char *key=string(v,"key"),*action=string(v,"action"),*condition=string(v,"expect");
        const char *value=string(v,"value"),*expected=string(v,"expected");
        if(!hg_guard_setting_key_is_valid(key) || !action || !condition)return -EINVAL;
        struct RaftSettingEdit *e=&t->edits[t->count++];strcpy(e->key,key);
        if(!strcmp(action,"put")) {
            if(!hg_guard_setting_value_is_valid(value))return -EINVAL;
            e->action=HG_SETTING_PUT;strcpy(e->value,value);
        } else if(!strcmp(action,"delete") && !hive_config_get(v,"value"))e->action=HG_SETTING_DELETE;
        else return -EINVAL;
        if(!strcmp(condition,"any"))e->condition=HG_SETTING_ANY;
        else if(!strcmp(condition,"absent"))e->condition=HG_SETTING_ABSENT;
        else if(!strcmp(condition,"exists"))e->condition=HG_SETTING_EXISTS;
        else if(!strcmp(condition,"value")) {
            if(!hg_guard_setting_value_is_valid(expected))return -EINVAL;
            e->condition=HG_SETTING_MATCH;strcpy(e->expected,expected);
        } else return -EINVAL;
        if(e->condition!=HG_SETTING_MATCH && hive_config_get(v,"expected"))return -EINVAL;
    }
    qsort(t->edits,t->count,sizeof(*t->edits),edit_order);
    return hg_mutation_valid(cmd,cfg->cluster_id)?0:-EINVAL;
}
/* Integer text is parsed exactly, never through JSON floating point. */
static int number(const struct hive_config_value *root,const char *key,uint64_t maximum,uint64_t fallback,uint64_t *out)
{
    const struct hive_config_value *v=hive_config_get(root,key);
    if(!v){*out=fallback;return 0;}
    if(v->type!=HIVE_CONFIG_NUMBER || !v->text || !*v->text || strspn(v->text,"0123456789")!=strlen(v->text))return -EINVAL;
    errno=0;char *end;unsigned long long x=strtoull(v->text,&end,10);
    if(errno || *end || x>maximum)return -EINVAL;
    *out=x;return 0;
}
static int attributes(const struct hive_config_value *root,uint32_t default_mode,
    uint32_t *out_mode,uint32_t *out_uid,uint32_t *out_gid,struct hg_fs_time *out_time)
{
    const struct hive_config_value *seconds=hive_config_get(root,"created_seconds"),*ns=hive_config_get(root,"created_nanoseconds");
    if(!seconds || !ns || seconds->type!=HIVE_CONFIG_NUMBER ||
       !seconds->text || !*seconds->text)return -EINVAL;
    const char *digits=seconds->text+(*seconds->text=='-');
    if(!*digits || strspn(digits,"0123456789")!=strlen(digits))return -EINVAL;
    errno=0;char *end;long long sec=strtoll(seconds->text,&end,10);if(errno || *end)return -EINVAL;
    uint64_t mode,uid,gid,nanos;
    if(number(root,"mode",07777,default_mode,&mode) || number(root,"uid",UINT32_MAX,0,&uid) ||
       number(root,"gid",UINT32_MAX,0,&gid) || number(root,"created_nanoseconds",999999999,0,&nanos))return -EINVAL;
    *out_mode=mode;*out_uid=uid;*out_gid=gid;*out_time=(struct hg_fs_time){sec,nanos};return 0;
}
static int volume_request(const struct hg_runtime_config *cfg,const struct hive_config_value *root,bool bootstrap,struct RaftCmd *cmd)
{
    const char *const allowed[]={"op","request_id","mode","uid","gid","created_seconds","created_nanoseconds"};
    if(cfg->mode!=HG_MODE_DEVELOPMENT && cfg->mode!=HG_MODE_CLUSTER_TEST)return -EOPNOTSUPP;
    if(!fields(root,allowed,7))return -EINVAL;
    const char *id=string(root,"request_id");
    if(!id || !*id || strlen(id)>128)return -EINVAL;
    uint32_t mode,uid,gid;struct hg_fs_time created;
    if(attributes(root,0755,&mode,&uid,&gid,&created))return -EINVAL;
    cmd->op_type=bootstrap?HG_OP_FS_BOOTSTRAP:HG_OP_FS_CREATE_VOLUME;
    struct RaftFsVolumeTxn *t=&cmd->u.fs_volume;t->request_length=strlen(id);memcpy(t->request,id,t->request_length);
    t->cluster_id=cfg->cluster_id;t->mode=mode;t->uid=uid;t->gid=gid;t->created=created;
    return hg_mutation_valid(cmd,cfg->cluster_id)?0:-EINVAL;
}
static int object_request(const struct hg_runtime_config *cfg,const struct hive_config_value *root,struct RaftCmd *cmd)
{
    const char *const allowed[]={"op","request_id","parent_origin_volume_id","parent_inode_id","name_hex","type",
        "mode","uid","gid","created_seconds","created_nanoseconds","expected_parent_generation"};
    if(cfg->mode!=HG_MODE_DEVELOPMENT && cfg->mode!=HG_MODE_CLUSTER_TEST)return -EOPNOTSUPP;
    if(!fields(root,allowed,12))return -EINVAL;
    const char *id=string(root,"request_id"),*type=string(root,"type"),*name=string(root,"name_hex");
    if(!id || !*id || strlen(id)>128 || !type || !name || !*name || strlen(name)%2 || strlen(name)>2*HG_FS_NAME_MAX)return -EINVAL;
    cmd->op_type=HG_OP_FS_CREATE_OBJECT;struct RaftFsCreateTxn *t=&cmd->u.fs_create;
    if(!strcmp(type,"file"))t->type=HG_FS_REGULAR;
    else if(!strcmp(type,"directory"))t->type=HG_FS_DIRECTORY;
    else return -EOPNOTSUPP;
    if(number(root,"parent_origin_volume_id",UINT64_MAX,0,&t->parent.origin_volume_id) ||
       number(root,"parent_inode_id",UINT64_MAX,0,&t->parent.inode_id))return -EINVAL;
    t->name.length=strlen(name)/2;
    for(unsigned i=0;i<t->name.length;++i) {
        char pair[3]={name[2*i],name[2*i+1],0};
        if(strspn(pair,"0123456789abcdefABCDEF")!=2)return -EINVAL;
        t->name.bytes[i]=strtoul(pair,NULL,16);
    }
    if(hive_config_get(root,"expected_parent_generation")) {
        t->has_expected_generation=1;
        if(number(root,"expected_parent_generation",UINT64_MAX,0,&t->expected_generation) || !t->expected_generation)return -EINVAL;
    }
    if(attributes(root,t->type==HG_FS_REGULAR?0644:0755,&t->mode,&t->uid,&t->gid,&t->created))return -EINVAL;
    t->cluster_id=cfg->cluster_id;t->request_length=strlen(id);memcpy(t->request,id,t->request_length);
    return hg_mutation_valid(cmd,cfg->cluster_id)?0:-EINVAL;
}
void hg_guard_control_request(const struct hg_runtime_config *cfg, const char *input, size_t length,
                    char response[4096])
{
    struct hive_config_value *root = NULL; char error[128];
    int rc = hive_config_parse(input, length, &root, error, sizeof(error));
    const char *op = rc ? NULL : string(root, "op");
    uint64_t index = 0;
    if (!rc && op && !strcmp(op, "raft_status")) {
        struct hg_consensus_status s; hg_consensus_status(&s);
        snprintf(response,4096,"{\"status\":0,\"ready\":%s,\"leader\":%s,\"stored\":%"PRIu64
                 ",\"committed\":%"PRIu64",\"applied\":%"PRIu64",\"metadata_index\":%"PRIu64
                 ",\"metadata_term\":%"PRIu64",\"term\":%"PRIu64",\"leader_id\":%"PRIu64
                 ",\"leader_address\":\"%s\",\"voters\":%u,\"quorum\":%u,\"application_failures\":%"PRIu64",\"snapshot_index\":%"PRIu64",\"snapshot_term\":%"PRIu64"}",
                 s.ready?"true":"false",s.leader?"true":"false",s.stored,s.committed,s.applied,s.metadata.index,
                 s.metadata.term,s.term,s.leader_id,s.leader_address,s.voters,s.quorum,s.application_failures,s.snapshot_index,s.snapshot_term);
        hive_config_free(root); return;
    } else if(!rc && op && !strcmp(op,"raft_checkpoint")) {
        rc=hg_consensus_checkpoint(&index);
        if(!rc) {
            snprintf(response,4096,"{\"status\":0,\"checkpoint_requested\":true,\"index\":%"PRIu64"}",index);
            hive_config_free(root);return;
        }
    } else if(!rc && op && !strcmp(op,"fs_create")) {
        struct RaftCmd cmd={0};rc=object_request(cfg,root,&cmd);
        if(!rc) {
            struct hg_meta_result result;rc=hg_consensus_submit(&cmd,&result,&index);
            if(!rc) {
                struct hg_fs_object_result created={0};if(!result.code)rc=hg_fs_object_result_decode(result.data,result.length,&created);
                if(!rc) {
                    snprintf(response,4096,"{\"status\":0,\"outcome\":%u,\"index\":%"PRIu64",\"original_index\":%"PRIu64
                        ",\"replayed\":%s,\"oid\":{\"origin_volume_id\":%"PRIu64",\"inode_id\":%"PRIu64"},\"parent_generation\":%"PRIu64"}",
                        result.code,index,result.original_position.index,result.replayed?"true":"false",
                        created.oid.origin_volume_id,created.oid.inode_id,created.parent_generation);
                    hive_config_free(root);return;
                }
            }
        }
    } else if(!rc && hg_fs_read_control_operation(op)) {
        rc=hg_fs_read_control_request(cfg,root,response);
        if(!rc){hive_config_free(root);return;}
    } else if(!rc && op && (!strcmp(op,"fs_bootstrap") || !strcmp(op,"fs_volume_create"))) {
        struct RaftCmd cmd={0};rc=volume_request(cfg,root,!strcmp(op,"fs_bootstrap"),&cmd);
        if(!rc) {
            struct hg_meta_result result;rc=hg_consensus_submit(&cmd,&result,&index);
            if(!rc) {
                struct hg_fs_volume_result created={0};
                if(!result.code)rc=hg_fs_volume_result_decode(result.data,result.length,&created);
                if(!rc) {
                    snprintf(response,4096,"{\"status\":0,\"outcome\":%u,\"index\":%"PRIu64
                        ",\"original_index\":%"PRIu64",\"replayed\":%s,\"volume_id\":%"PRIu64
                        ",\"root\":{\"origin_volume_id\":%"PRIu64",\"inode_id\":%"PRIu64"}}",
                        result.code,index,result.original_position.index,result.replayed?"true":"false",
                        created.volume_id,created.root.origin_volume_id,created.root.inode_id);
                    hive_config_free(root);return;
                }
            }
        }
    } else if (!rc && op && (!strcmp(op,"setting_put") || !strcmp(op,"settings_txn"))) {
        struct RaftCmd cmd={0};
        if(!strcmp(op,"settings_txn"))rc=settings_request(cfg,root,&cmd);
        else {
            const char *id=string(root,"request_id"),*key=string(root,"key"),*value=string(root,"value");
            if(!id || !*id || strlen(id)>128 || !hg_guard_setting_key_is_valid(key) ||
                !hg_guard_setting_value_is_valid(value))rc=-EINVAL;
            else {
                cmd.op_type=HG_OP_PUT_SETTING_TXN;struct RaftSettingTxn *s=&cmd.u.setting_txn;
                s->request_length=strlen(id);memcpy(s->request,id,s->request_length);
                s->setting.cluster_id=cfg->cluster_id;strcpy(s->setting.key,key);strcpy(s->setting.value,value);
            }
        }
        if(!rc) {
            struct hg_meta_result result;
            rc = hg_consensus_submit(&cmd,&result,&index);
            if (!rc) {
                char escaped[HG_META_MAX_RESULT*6+1];
                char text[HG_META_MAX_RESULT+1];
                memcpy(text,result.data,result.length); text[result.length]=0; escape(escaped,text);
                snprintf(response,4096,"{\"status\":0,\"outcome\":%u,\"index\":%"PRIu64
                    ",\"original_index\":%"PRIu64",\"replayed\":%s,\"value\":\"%.1800s\"}",
                    result.code,index,result.original_position.index,result.replayed?"true":"false",escaped);
                hive_config_free(root); return;
            }
        }
    } else if (!rc && op && !strcmp(op,"fragment_allocate")) {
        uint64_t id;rc=hg_kv_alloc_estripe_id(cfg->node_id,&id);
        if(!rc) {
            snprintf(response,4096,"{\"status\":0,\"consistency\":\"node-local-physical\",\"fragment_id\":%"PRIu64"}",id);
            hive_config_free(root);return;
        }
    } else if (!rc && op && !strcmp(op,"metadata_digest")) {
        uint8_t digest[32];struct hg_meta_position pos;
        rc=hg_meta_store_digest(digest,&pos);
        if(!rc) {
            char hex[65];for(unsigned i=0;i<32;++i)sprintf(hex+2*i,"%02x",digest[i]);
            snprintf(response,4096,"{\"status\":0,\"consistency\":\"local-diagnostic\",\"digest\":\"%s\",\"metadata_index\":%"PRIu64",\"metadata_term\":%"PRIu64"}",hex,pos.index,pos.term);
            hive_config_free(root);return;
        }
    } else if (!rc && op && (!strcmp(op,"setting_get") || !strcmp(op,"setting_get_local"))) {
        char value[HG_CLUSTER_SETTING_VALUE_MAX], escaped[HG_CLUSTER_SETTING_VALUE_MAX*6+1];
        bool local=!strcmp(op,"setting_get_local");
        rc=local?hg_consensus_read_local_setting(string(root,"key"),value):hg_consensus_read_setting(string(root,"key"),value);
        if (!rc) {
            escape(escaped,value); snprintf(response,4096,"{\"status\":0,\"consistency\":\"%s\",\"value\":\"%s\"}",local?"local-diagnostic":"linearizable",escaped);
            hive_config_free(root); return;
        }
    } else if (!rc) rc = -EOPNOTSUPP;
    struct hg_consensus_status status;hg_consensus_status(&status);
    snprintf(response,4096,"{\"status\":%d,\"leader_id\":%"PRIu64",\"leader_address\":\"%s\",\"outcome_unknown\":%s}",
        rc,status.leader_id,status.leader_address,(rc==-ETIMEDOUT || rc==-EAGAIN)?"true":"false");
    hive_config_free(root);
}
