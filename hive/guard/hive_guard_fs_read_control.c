#include "hive_guard_fs_read_control.h"
#include "hive_guard_consensus.h"
#include <errno.h>
#include <inttypes.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
struct output {char *text;size_t used;int error;};
static void append(struct output *o,const char *fmt,...)
{
    if(o->error)return;
    va_list args;va_start(args,fmt);int n=vsnprintf(o->text+o->used,HG_FS_READ_RESPONSE-o->used,fmt,args);va_end(args);
    if(n<0 || (size_t)n>=HG_FS_READ_RESPONSE-o->used)o->error=-E2BIG;else o->used+=n;
}
static void oid(struct output *o,struct hg_fs_oid id)
{append(o,"{\"origin_volume_id\":%"PRIu64",\"inode_id\":%"PRIu64"}",id.origin_volume_id,id.inode_id);}
static void hex(struct output *o,const uint8_t *bytes,size_t length)
{for(size_t i=0;i<length;++i)append(o,"%02x",bytes[i]);}
static void timestamp(struct output *o,struct hg_fs_time t)
{append(o,"{\"seconds\":%"PRId64",\"nanoseconds\":%u}",t.seconds,t.nanoseconds);}
static void record(struct output *o,const struct hg_fs_record *r)
{
    if(hg_fs_record_validate(r)){o->error=-EINVAL;return;}
    if(r->kind==HG_FS_VOLUME){append(o,"\"volume\":{\"volume_id\":%"PRIu64",\"generation\":%"PRIu64",\"root\":",r->u.volume.volume_id,r->u.volume.generation);oid(o,r->u.volume.root);append(o,"}");}
    else if(r->kind==HG_FS_ANCHOR){append(o,"\"anchor\":{\"cluster_id\":%"PRIu64",\"generation\":%"PRIu64",\"root\":",r->u.anchor.cluster_id,r->u.anchor.generation);oid(o,r->u.anchor.root);append(o,"}");}
    else if(r->kind==HG_FS_INODE) {
        const struct hg_fs_inode *i=&r->u.inode;append(o,"\"lifecycle\":\"%s\",",i->lifecycle==HG_FS_ACTIVE?"active":"retained-unlinked");append(o,"\"inode\":{\"oid\":");oid(o,i->oid);
        append(o,",\"type\":%u,\"content\":%u,\"mode\":%u,\"uid\":%u,\"gid\":%u,\"generation\":%"PRIu64",\"size\":%"PRIu64
            ",\"ordinary_links\":%"PRIu64",\"subdirectories\":%"PRIu64",\"parent\":",i->type,i->content,i->mode,i->uid,i->gid,i->generation,i->size,i->ordinary_links,i->subdirectories);
        if(i->has_parent)oid(o,i->parent);else append(o,"null");
        if(i->type==HG_FS_SYMLINK)append(o,",\"target_length\":%u",i->target_length);
        if(i->type==HG_FS_CHARACTER || i->type==HG_FS_BLOCK)append(o,",\"device_major\":%u,\"device_minor\":%u",i->device_major,i->device_minor);
        append(o,",\"atime\":");timestamp(o,i->atime);append(o,",\"mtime\":");timestamp(o,i->mtime);append(o,",\"ctime\":");timestamp(o,i->ctime);append(o,"}");
    } else o->error=-EINVAL;
}
int hg_fs_read_response(const struct hg_fs_read_request *q,const struct hg_fs_read_result *r,char response[HG_FS_READ_RESPONSE])
{
    if(!q || !r || !response)return -EINVAL;
    struct output o={.text=response};append(&o,"{\"status\":0,\"read_version\":1,\"consistency\":\"linearizable\",");
    if(q->kind==HG_FS_READ_PAGE) {
        if(r->count>HG_FS_READ_ENTRIES || r->cursor_length>HG_FS_READ_CURSOR_MAX)return -E2BIG;
        append(&o,"\"directory\":");oid(&o,q->oid);append(&o,",\"generation\":%"PRIu64",\"entries\":[",r->generation);
        for(size_t i=0;i<r->count;++i){char entry[HG_FS_READ_ENTRY_JSON];int n=hg_fs_read_entry_json(&r->entries[i],entry,sizeof(entry));if(n<0)return n;append(&o,"%s%s",i?",":"",entry);}
        append(&o,"],\"entries_bytes\":%zu,\"has_more\":%s,\"cursor\":\"",r->entries_bytes,r->more?"true":"false");hex(&o,r->cursor,r->cursor_length);append(&o,"\"");
    } else {
        if(q->kind==HG_FS_READ_CHILD) {
            append(&o,"\"entry\":{\"name_hex\":\"");hex(&o,r->dentry.name.bytes,r->dentry.name.length);
            append(&o,"\",\"parent\":");oid(&o,r->dentry.parent);append(&o,",\"child\":");oid(&o,r->dentry.child);append(&o,",\"type\":%u,\"generation\":%"PRIu64"},",r->dentry.child_type,r->dentry.generation);
        }
        record(&o,&r->record);
    }
    append(&o,"}");return o.error;
}
bool hg_fs_read_control_operation(const char *name)
{
    return name && (!strcmp(name,"fs_object_get") || !strcmp(name,"fs_volume_get") || !strcmp(name,"fs_anchor_get") || !strcmp(name,"fs_child_get") || !strcmp(name,"fs_dir_list"));
}
static int number(const struct hive_config_value *object,const char *name,uint64_t fallback,uint64_t *out)
{
    const struct hive_config_value *v=hive_config_get(object,name);if(!v){*out=fallback;return 0;}
    return v->type==HIVE_CONFIG_NUMBER?hive_config_u64(v,out):-EINVAL;
}
static int nibble(char c)
{if(c>='0' && c<='9')return c-'0';if(c>='a' && c<='f')return c-'a'+10;if(c>='A' && c<='F')return c-'A'+10;return -1;}
static int unhex(const struct hive_config_value *root,const char *name,uint8_t *out,size_t capacity,size_t *length,bool optional)
{
    const struct hive_config_value *v=hive_config_get(root,name);*length=0;
    if(!v)return optional?0:-EINVAL;
    if(v->type!=HIVE_CONFIG_STRING)return -EINVAL;
    size_t n=strlen(v->text);if(n%2 || n/2>capacity)return -EBADMSG;
    for(size_t i=0;i<n/2;++i){int a=nibble(v->text[2*i]),b=nibble(v->text[2*i+1]);if(a<0 || b<0)return -EBADMSG;out[i]=(a<<4)|b;}
    *length=n/2;return 0;
}
int hg_fs_read_control_request(const struct hg_runtime_config *cfg,const struct hive_config_value *root,char response[HG_FS_READ_RESPONSE])
{
    if(cfg->mode!=HG_MODE_DEVELOPMENT && cfg->mode!=HG_MODE_CLUSTER_TEST)return -EOPNOTSUPP;
    const char *op=hive_config_get(root,"op")->text;struct hg_fs_read_request q={.cluster_id=cfg->cluster_id};
    if(!strcmp(op,"fs_object_get"))q.kind=HG_FS_READ_OBJECT;
    else if(!strcmp(op,"fs_volume_get"))q.kind=HG_FS_READ_VOLUME;
    else if(!strcmp(op,"fs_anchor_get"))q.kind=HG_FS_READ_ANCHOR;
    else if(!strcmp(op,"fs_child_get"))q.kind=HG_FS_READ_CHILD;
    else if(!strcmp(op,"fs_dir_list"))q.kind=HG_FS_READ_PAGE;
    else return -EOPNOTSUPP;
    for(const struct hive_config_value *v=root->children;v;v=v->next) {
        const char *k=v->name;bool allowed=!strcmp(k,"op");
        if(q.kind==HG_FS_READ_OBJECT)allowed|=!strcmp(k,"origin_volume_id") || !strcmp(k,"inode_id");
        if(q.kind==HG_FS_READ_VOLUME)allowed|=!strcmp(k,"volume_id");
        if(q.kind==HG_FS_READ_CHILD || q.kind==HG_FS_READ_PAGE)allowed|=!strcmp(k,"parent_origin_volume_id") || !strcmp(k,"parent_inode_id");
        if(q.kind==HG_FS_READ_CHILD)allowed|=!strcmp(k,"name_hex");
        if(q.kind==HG_FS_READ_PAGE)allowed|=!strcmp(k,"limit") || !strcmp(k,"byte_limit") || !strcmp(k,"cursor") || !strcmp(k,"extended");
        if(!allowed)return -EINVAL;
    }
    int rc=0;
    if(q.kind==HG_FS_READ_OBJECT || q.kind==HG_FS_READ_CHILD || q.kind==HG_FS_READ_PAGE) {
        rc=number(root,q.kind==HG_FS_READ_OBJECT?"origin_volume_id":"parent_origin_volume_id",0,&q.oid.origin_volume_id);
        if(!rc)rc=number(root,q.kind==HG_FS_READ_OBJECT?"inode_id":"parent_inode_id",0,&q.oid.inode_id);
    }
    if(!rc && q.kind==HG_FS_READ_VOLUME)rc=number(root,"volume_id",0,&q.volume_id);
    if(!rc && q.kind==HG_FS_READ_CHILD){size_t n;rc=unhex(root,"name_hex",q.name.bytes,sizeof(q.name.bytes),&n,false);q.name.length=n;}
    if(!rc && q.kind==HG_FS_READ_PAGE) {
        uint64_t limit,bytes;rc=number(root,"limit",HG_FS_READ_ENTRIES,&limit);
        if(!rc)rc=number(root,"byte_limit",HG_FS_READ_PAGE_JSON,&bytes);
        if(!rc && (limit>HG_FS_READ_ENTRIES || bytes>HG_FS_READ_PAGE_JSON))rc=-E2BIG;
        if(!rc){q.limit=limit;q.byte_limit=bytes;rc=unhex(root,"cursor",q.cursor,sizeof(q.cursor),&q.cursor_length,true);}
        const struct hive_config_value *extended=hive_config_get(root,"extended");
        if(extended){if(extended->type!=HIVE_CONFIG_BOOL)rc=-EINVAL;else q.extended=!strcmp(extended->text,"true");}
    }
    struct hg_fs_read_result result;if(!rc)rc=hg_consensus_read_fs(&q,&result);
    return rc?rc:hg_fs_read_response(&q,&result,response);
}
