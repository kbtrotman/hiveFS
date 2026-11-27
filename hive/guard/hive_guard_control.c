/* Typed administrative JSON dispatch; Unix transport/lifecycle stays separate. */
#include "hive_guard_control_internal.h"
#include "hive_guard_consensus.h"
#include "hive_guard_metadata.h"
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
