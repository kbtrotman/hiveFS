#include "hive_guard_metadata.h"
#include "hive_guard_allocation.h"
#include "hive_guard_fs_volume.h"
#include "hive_guard_fs_create.h"
#include "hive_guard_fs_namespace.h"
/* The registry gives an explicit disposition to every codec operation. */
enum { classified=0
#define HG_MUTATION(name,kind,enabled) +1
#include "hive_guard_mutations.def"
#undef HG_MUTATION
};
enum { defined=0
#define HG_RAFT_OPCODE(name,number) +1
#include "hive_guard_raft_opcodes.def"
#undef HG_RAFT_OPCODE
};
_Static_assert((unsigned)classified==(unsigned)defined,"classify every Raft mutation before enabling it");
const char *hg_mutation_class(uint16_t opcode)
{
    switch(opcode) {
#define HG_MUTATION(name,kind,enabled) case HG_OP_##name:return #kind;
#include "hive_guard_mutations.def"
#undef HG_MUTATION
    default:return NULL;
    }
}
bool hg_mutation_enabled(uint16_t opcode)
{
    switch(opcode) {
#define HG_MUTATION(name,kind,enabled) case HG_OP_##name:return (enabled)!=0;
#include "hive_guard_mutations.def"
#undef HG_MUTATION
    default:return false;
    }
}
bool hg_mutation_valid(const struct RaftCmd *cmd,uint64_t cluster)
{
    if(!cmd || !hg_mutation_enabled(cmd->op_type))return false;
    if(cmd->op_type==HG_OP_FS_LINK || cmd->op_type==HG_OP_FS_RENAME)return hg_fs_namespace_valid(cmd,cluster);
    if(cmd->op_type==HG_OP_FS_CREATE_SPECIAL)return hg_fs_special_command_valid(&cmd->u.fs_special,cluster);
    if(cmd->op_type==HG_OP_FS_SETATTR)return hg_fs_attr_command_valid(&cmd->u.fs_attr,cluster);
    if(cmd->op_type==HG_OP_FS_CREATE_OBJECT)return hg_fs_create_command_valid(&cmd->u.fs_create,cluster);
    if(cmd->op_type==HG_OP_FS_BOOTSTRAP || cmd->op_type==HG_OP_FS_CREATE_VOLUME)
        return hg_fs_volume_command_valid(&cmd->u.fs_volume,cluster);
    if(cmd->op_type==HG_OP_RESERVE_IDS_INTERNAL) {
        const struct RaftAllocationTxn *t=&cmd->u.allocation;uint8_t name[HG_ALLOCATION_NAME_SIZE];
        struct hg_allocation_scope scope={t->kind,t->cluster_id,t->origin_volume_id};
        return t->cluster_id==cluster && t->request_length && t->request_length<=sizeof(t->request) &&
            t->count && !hg_allocation_name(&scope,name);
    }
    if(cmd->op_type==HG_OP_PUT_SETTING_TXN) {
        const struct RaftSettingTxn *t=&cmd->u.setting_txn;
        return t->request_length && t->request_length<=sizeof(t->request) && !t->setting.flags &&
            t->setting.cluster_id==cluster && hg_guard_setting_key_is_valid(t->setting.key) &&
            hg_guard_setting_value_is_valid(t->setting.value);
    }
    const struct RaftSettingsTxn *t=&cmd->u.settings_txn;
    if(t->cluster_id!=cluster || !cluster || !t->request_length || t->request_length>sizeof(t->request) ||
       !t->count || t->count>HG_SETTING_EDITS_MAX)return false;
    for(unsigned i=0;i<t->count;++i) {
        const struct RaftSettingEdit *e=&t->edits[i];
        if(!hg_guard_setting_key_is_valid(e->key) || (i && strcmp(t->edits[i-1].key,e->key)>=0) ||
            (e->action!=HG_SETTING_PUT && e->action!=HG_SETTING_DELETE) || e->condition>HG_SETTING_EXISTS ||
            (e->action==HG_SETTING_PUT ? !hg_guard_setting_value_is_valid(e->value):e->value[0]!=0) ||
            (e->condition==HG_SETTING_MATCH ? !hg_guard_setting_value_is_valid(e->expected):e->expected[0]!=0))return false;
    }
    return true;
}
size_t hg_setting_key(uint64_t cluster,const char *name,uint8_t key[80])
{
    size_t n=strlen(name);memcpy(key,"gs\0\1",4);
    for(unsigned i=0;i<8;++i)key[4+i]=cluster>>(56-8*i);
    key[12]=0;key[13]=n;memcpy(key+14,name,n);return n+14;
}
static size_t setting_value(const char *s,uint8_t value[264])
{
    size_t n=strlen(s);memcpy(value,"HGSV\0\1",6);value[6]=n>>8;value[7]=n;
    memcpy(value+8,s,n);return n+8;
}
int hg_mutation_begin(const struct RaftCmd *cmd,struct hg_meta_position position,
                     const void *canonical,size_t length,struct hg_meta_txn **tx)
{
    if(cmd->op_type==HG_OP_FS_LINK || cmd->op_type==HG_OP_FS_RENAME) {
        bool rename=cmd->op_type==HG_OP_FS_RENAME;
        uint64_t cluster=rename?cmd->u.fs_rename.cluster_id:cmd->u.fs_link.cluster_id;if(!hg_fs_namespace_valid(cmd,cluster))return -EOPNOTSUPP;
        uint8_t scope[10]={'f','n'};for(unsigned i=0;i<8;++i)scope[2+i]=cluster>>(56-8*i);
        struct hg_meta_identity id={scope,sizeof(scope),rename?cmd->u.fs_rename.request:cmd->u.fs_link.request,
            rename?cmd->u.fs_rename.request_length:cmd->u.fs_link.request_length};return hg_meta_txn_begin(position,&id,canonical,length,tx);
    }
    if(cmd->op_type==HG_OP_FS_SETATTR) {
        const struct RaftFsAttrTxn *t=&cmd->u.fs_attr;if(!hg_fs_attr_command_valid(t,t->cluster_id))return -EOPNOTSUPP;
        uint8_t scope[10]={'f','a'};for(unsigned i=0;i<8;++i)scope[2+i]=t->cluster_id>>(56-8*i);
        struct hg_meta_identity id={scope,sizeof(scope),t->request,t->request_length};return hg_meta_txn_begin(position,&id,canonical,length,tx);
    }
    if(cmd->op_type==HG_OP_FS_CREATE_OBJECT || cmd->op_type==HG_OP_FS_CREATE_SPECIAL) {
        const struct RaftFsCreateTxn *t=cmd->op_type==HG_OP_FS_CREATE_OBJECT?&cmd->u.fs_create:&cmd->u.fs_special.common;
        if(!hg_mutation_valid(cmd,t->cluster_id))return -EOPNOTSUPP;
        uint8_t scope[10]={'f','o'};for(unsigned i=0;i<8;++i)scope[2+i]=t->cluster_id>>(56-8*i);
        struct hg_meta_identity id={scope,sizeof(scope),t->request,t->request_length};
        return hg_meta_txn_begin(position,&id,canonical,length,tx);
    }
    if(cmd->op_type==HG_OP_FS_BOOTSTRAP || cmd->op_type==HG_OP_FS_CREATE_VOLUME) {
        const struct RaftFsVolumeTxn *t=&cmd->u.fs_volume;
        if(!hg_fs_volume_command_valid(t,t->cluster_id))return -EOPNOTSUPP;
        uint8_t scope[10]={'f','v'};for(unsigned i=0;i<8;++i)scope[2+i]=t->cluster_id>>(56-8*i);
        struct hg_meta_identity id={scope,sizeof(scope),t->request,t->request_length};
        return hg_meta_txn_begin(position,&id,canonical,length,tx);
    }
    if(cmd->op_type==HG_OP_RESERVE_IDS_INTERNAL) {
        const struct RaftAllocationTxn *t=&cmd->u.allocation;
        if(!hg_mutation_valid(cmd,t->cluster_id))return -EOPNOTSUPP;
        uint8_t scope[10]={'a','c'};for(unsigned i=0;i<8;++i)scope[2+i]=t->cluster_id>>(56-8*i);
        struct hg_meta_identity id={scope,sizeof(scope),t->request,t->request_length};
        return hg_meta_txn_begin(position,&id,canonical,length,tx);
    }
    bool single=cmd->op_type==HG_OP_PUT_SETTING_TXN;
    uint64_t cluster=single?cmd->u.setting_txn.setting.cluster_id:cmd->u.settings_txn.cluster_id;
    if(!hg_mutation_valid(cmd,cluster))return -EOPNOTSUPP;
    uint8_t scope[10]={'g','s'};
    for(unsigned i=0;i<8;++i)scope[2+i]=cluster>>(56-8*i);
    struct hg_meta_identity identity={.scope=scope,.scope_length=sizeof(scope),
        .request=single?cmd->u.setting_txn.request:cmd->u.settings_txn.request,
        .request_length=single?cmd->u.setting_txn.request_length:cmd->u.settings_txn.request_length};
    return hg_meta_txn_begin(position,&identity,canonical,length,tx);
}
int hg_mutation_stage(const struct RaftCmd *cmd,struct hg_meta_txn *tx)
{
    if(cmd->op_type==HG_OP_FS_LINK || cmd->op_type==HG_OP_FS_RENAME)return hg_fs_namespace_stage(cmd,tx);
    if(cmd->op_type==HG_OP_FS_SETATTR)return hg_fs_attr_stage(&cmd->u.fs_attr,tx);
    if(cmd->op_type==HG_OP_FS_CREATE_OBJECT || cmd->op_type==HG_OP_FS_CREATE_SPECIAL)return hg_fs_create_stage(cmd,tx);
    if(cmd->op_type==HG_OP_FS_BOOTSTRAP || cmd->op_type==HG_OP_FS_CREATE_VOLUME)return hg_fs_volume_stage(cmd,tx);
    if(cmd->op_type==HG_OP_RESERVE_IDS_INTERNAL)return hg_allocation_stage(&cmd->u.allocation,tx,NULL);
    if(cmd->op_type==HG_OP_PUT_SETTING_TXN) {
        const struct RaftClusterSetting *s=&cmd->u.setting_txn.setting;
        uint8_t key[80],value[264];size_t k=hg_setting_key(s->cluster_id,s->key,key),n=setting_value(s->value,value);
        int rc=hg_meta_txn_put(tx,key,k,value,n);
        return rc?rc:hg_meta_txn_set_result(tx,HG_META_OK,s->value,strlen(s->value));
    }
    if(cmd->op_type!=HG_OP_SETTINGS_TXN)return -EOPNOTSUPP;
    const struct RaftSettingsTxn *t=&cmd->u.settings_txn;
    /* Evaluate every condition against the prior state before staging any edit.
     * A business conflict commits only its deterministic result/control records. */
    for(unsigned i=0;i<t->count;++i) {
        const struct RaftSettingEdit *e=&t->edits[i];uint8_t key[80],expected[264],*old=NULL;
        size_t k=hg_setting_key(t->cluster_id,e->key,key),length=0;
        int rc=hg_meta_txn_get(tx,key,k,&old,&length);
        if(rc && rc!=-ENOENT)return rc;
        if(!rc && (length<8 || memcmp(old,"HGSV\0\1",6) || length-8>=256 ||
             length-8!=((size_t)old[6]<<8|old[7]) || memchr(old+8,0,length-8))) {free(old);return -EBADMSG;}
        free(old);
        if(e->condition==HG_SETTING_ANY)continue;
        enum hg_meta_expectation condition=e->condition==HG_SETTING_ABSENT?HG_META_ABSENT:
            e->condition==HG_SETTING_EXISTS?HG_META_EXISTS:HG_META_VALUE_EQUALS;
        size_t n=e->condition==HG_SETTING_MATCH?setting_value(e->expected,expected):0;
        rc=hg_meta_txn_expect(tx,key,k,condition,expected,n);
        if(rc)return rc<0?rc:0;
    }
    for(unsigned i=0;i<t->count;++i) {
        const struct RaftSettingEdit *e=&t->edits[i];uint8_t key[80],value[264];
        size_t k=hg_setting_key(t->cluster_id,e->key,key);int rc;
        if(e->action==HG_SETTING_DELETE)rc=hg_meta_txn_delete(tx,key,k);
        else rc=hg_meta_txn_put(tx,key,k,value,setting_value(e->value,value));
        if(rc)return rc;
    }
    char count='0'+t->count;
    return hg_meta_txn_set_result(tx,HG_META_OK,&count,1);
}
