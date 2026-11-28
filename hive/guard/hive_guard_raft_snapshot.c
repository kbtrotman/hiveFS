#include "hive_guard_raft_snapshot.h"
#include "hive_guard_consensus.h"
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <stdio.h>

static struct {
    struct raft *raft;uint64_t cluster;uint8_t group[32];bool starting,requested;
    struct hg_raft_member_config members[HG_CONFIG_MAX_MEMBERS];size_t count;
    int (*put)(struct raft_io *,unsigned,struct raft_io_snapshot_put *,const struct raft_snapshot *,raft_io_snapshot_put_cb);
} s;
static void event(const char *phase,uint64_t index)
{hg_consensus_event(phase,index,s.raft->last_stored,s.raft->commit_index,s.raft->last_applied);}
static _Noreturn void failed(const char *what,int rc)
{fprintf(stderr,"hive_guard: unrecoverable Raft checkpoint %s (%d); retained artifacts require verified restart\n",what,rc);_exit(74);}
bool hg_raft_snapshot_membership(const struct raft_configuration *conf,uint64_t configuration_index)
{
    if(!conf || configuration_index!=1 || conf->n!=s.count)return false;
    for(size_t i=0;i<s.count;++i) {
        bool found=false;
        for(unsigned j=0;j<conf->n;++j)if(conf->servers[j].id==s.members[i].id &&
            conf->servers[j].role==(s.members[i].voter?RAFT_VOTER:RAFT_STANDBY) &&
            !strcmp(conf->servers[j].address,s.members[i].address))found=true;
        if(!found)return false;
    }
    return true;
}
int hg_raft_snapshot_capture(struct raft_fsm *fsm,struct raft_buffer **buffers,unsigned *count)
{
    (void)fsm;uint64_t index=s.raft->last_applied,term=0;
    const struct raft_trail *trail=&s.raft->trail;
    if(!trail->size || !index || index!=s.raft->commit_index || index>s.raft->last_stored)return RAFT_BUSY;
    for(unsigned i=trail->front;i!=trail->back;i=(i+1)%trail->size)
        if(trail->records[i].index>=index){term=trail->records[i].term;break;}
    if(!term)return RAFT_BUSY;
    event("snapshot_before_capture",index);
    uint8_t *data=NULL;size_t length=0;
    int rc=hg_snapshot_export(s.cluster,s.group,(struct hg_meta_position){term,index},&data,&length);
    if(rc){fprintf(stderr,"hive_guard: checkpoint export refused (%d); no compaction\n",rc);return RAFT_INVALID;}
    struct raft_buffer *b=raft_malloc(sizeof(*b));if(!b){free(data);return RAFT_NOMEM;}
    b->base=raft_malloc(length);if(!b->base){free(data);raft_free(b);return RAFT_NOMEM;}
    memcpy(b->base,data,length);free(data);b->len=length;*buffers=b;*count=1;
    event("snapshot_captured",index);return 0;
}
int hg_raft_snapshot_restore(struct raft_fsm *fsm,struct raft_buffer *buffer)
{
    (void)fsm;struct hg_snapshot_view view={0};
    int rc=hg_snapshot_decode(buffer->base,buffer->len,s.cluster,s.group,&view);
    if(rc)failed("restore validation",rc);
    uint64_t index=view.checkpoint.index;
    if(!s.starting && (s.raft->commit_index!=index || s.raft->trail.snapshot.index!=index ||
        s.raft->trail.snapshot.term!=view.checkpoint.term))failed("restore position",-EUCLEAN);
    struct hg_meta_position durable;
    rc=hg_meta_store_applied(&durable);if(rc)failed("metadata position",rc);
    event("snapshot_before_install",index);
    if(s.starting && durable.index>=view.metadata.index)rc=hg_snapshot_store_matches(&view,durable.index>view.metadata.index);
    else if(durable.index>view.metadata.index)rc=-ESTALE;
    else if(durable.index==view.metadata.index)rc=hg_snapshot_store_matches(&view,false);
    else rc=hg_snapshot_install(&view);
    if(!rc)rc=hg_snapshot_validate_store(s.cluster);
    if(rc)failed("RocksDB installation/graph validation",rc);
    event("snapshot_installed",index);
    hg_snapshot_view_close(&view);
    /* libraft's restore callback transfers ownership of data to the FSM. */
    raft_free(buffer->base);buffer->base=NULL;buffer->len=0;return 0;
}
int hg_raft_snapshot_loaded(const struct raft_snapshot *snapshot,struct hg_meta_position durable)
{
    if(!snapshot || snapshot->n_bufs!=1 || !hg_raft_snapshot_membership(&snapshot->configuration,snapshot->configuration_index))return -EUCLEAN;
    struct hg_snapshot_view view={0};int rc=hg_snapshot_decode(snapshot->bufs[0].base,snapshot->bufs[0].len,s.cluster,s.group,&view);
    if(!rc && (snapshot->index!=view.checkpoint.index || snapshot->term!=view.checkpoint.term))rc=-EUCLEAN;
    if(!rc && durable.index>view.metadata.index && durable.index<=view.checkpoint.index)rc=-EUCLEAN;
    if(!rc && durable.index>=view.metadata.index)rc=hg_snapshot_store_matches(&view,durable.index>view.metadata.index);
    hg_snapshot_view_close(&view);return rc;
}
struct put_request {struct raft_io_snapshot_put wrapped,*original;raft_io_snapshot_put_cb callback;uint64_t index;};
static void persisted(struct raft_io_snapshot_put *req,int status)
{
    struct put_request *p=(struct put_request *)req;
    if(status && status!=RAFT_CANCELED)failed("persistence",status);
    if(status==RAFT_CANCELED){p->callback(p->original,status);free(p);return;} /* 0.22.1 assumes success or shutdown cancellation. */
    event("snapshot_durable_before_memory_compaction",p->index);
    if(s.requested){raft_set_snapshot_threshold(s.raft,128);s.requested=false;}
    p->callback(p->original,status);
    event("snapshot_compacted",p->index);free(p);
}
static int put_snapshot(struct raft_io *io,unsigned trailing,struct raft_io_snapshot_put *request,
                        const struct raft_snapshot *snapshot,raft_io_snapshot_put_cb callback)
{
    if(snapshot->n_bufs!=1)return RAFT_INVALID;
    struct hg_snapshot_view view={0};
    int rc=hg_snapshot_decode(snapshot->bufs[0].base,snapshot->bufs[0].len,s.cluster,s.group,&view);
    if(!rc && (snapshot->n_bufs!=1 || snapshot->index!=view.checkpoint.index || snapshot->term!=view.checkpoint.term ||
       !hg_raft_snapshot_membership(&snapshot->configuration,snapshot->configuration_index)))rc=-EUCLEAN;
    hg_snapshot_view_close(&view);if(rc)failed("persistence validation",rc);
    struct put_request *p=calloc(1,sizeof(*p));if(!p)return RAFT_NOMEM;
    p->original=request;p->callback=callback;p->index=snapshot->index;
    event("snapshot_before_persist",p->index);
    rc=s.put(io,trailing,&p->wrapped,snapshot,persisted);
    if(rc){free(p);failed("persistence submission",rc);}return 0;
}
void hg_raft_snapshot_init(struct raft *raft,struct raft_io *io,const struct hg_runtime_config *cfg,const uint8_t group[32])
{
    s.raft=raft;s.cluster=cfg->cluster_id;s.starting=true;s.count=cfg->raft_count;
    memcpy(s.members,cfg->raft,cfg->raft_count*sizeof(*s.members));memset(s.group,0,32);if(group)memcpy(s.group,group,32);
    s.put=io->snapshot_put;io->snapshot_put=put_snapshot;
}
void hg_raft_snapshot_started(void){s.starting=false;}
void hg_raft_snapshot_request(void){s.requested=true;raft_set_snapshot_threshold(s.raft,1);}

bool hg_raft_snapshot_covers(const struct raft_snapshot *snapshot,struct hg_meta_position position)
{
    if(!snapshot || snapshot->n_bufs!=1)return false;
    struct hg_snapshot_view view={0};bool found=false;
    if(hg_snapshot_decode(snapshot->bufs[0].base,snapshot->bufs[0].len,s.cluster,s.group,&view))return false;
    for(size_t i=0;i<view.count;++i) {
        const struct hg_snapshot_record *r=&view.records[i];
        if(r->key_length!=15 || memcmp(r->key,"\0HGTX\1\5",7))continue;
        uint64_t term=0,index=0;
        for(unsigned j=0;j<8;++j){term=term<<8|r->value[8+j];index=index<<8|r->value[16+j];}
        if(index==position.index && term==position.term)found=true;
    }
    hg_snapshot_view_close(&view);return found;
}
