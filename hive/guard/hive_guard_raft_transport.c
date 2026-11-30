#include "hive_guard_raft_transport.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#define PREFACE_SIZE 40u
struct handshake {
    struct handshake *next;
    uv_stream_t *stream;
    void *stream_data;
    uv_write_t write;
    uv_timer_t timer;
    bool done, timer_closed, write_pending, write_complete;
    uint8_t received[PREFACE_SIZE];size_t length;
    raft_id id;char address[HG_CONFIG_ADDRESS_SIZE];
    struct raft_uv_connect *request;
    raft_uv_connect_cb connected;
};
static struct {
    uv_loop_t *loop;struct raft_uv_transport *transport;
    struct hg_raft_member_config peers[HG_CONFIG_MAX_MEMBERS];size_t count;
    uint64_t self;
    uint8_t preface[PREFACE_SIZE];
    struct handshake *head;
    raft_uv_accept_cb accepted;
    raft_uv_transport_close_cb closed;
    bool closing, underlying_closed;
    int (*listen)(struct raft_uv_transport *,raft_uv_accept_cb);
    int (*connect)(struct raft_uv_transport *,struct raft_uv_connect *,raft_id,const char *,raft_uv_connect_cb);
    void (*close)(struct raft_uv_transport *,raft_uv_transport_close_cb);
} t;
static bool peer(raft_id id,const char *address)
{
    for(size_t i=0;i<t.count;++i)
        if(t.peers[i].id==id && id!=t.self && !strcmp(t.peers[i].address,address)) return true;
    return false;
}
static void maybe_closed(void)
{
    if(t.closing && t.underlying_closed && !t.head && t.closed) {
        raft_uv_transport_close_cb cb=t.closed;t.closed=NULL;cb(t.transport);
    }
}
static void maybe_free(struct handshake *h)
{
    if(!h->done || !h->timer_closed || h->write_pending || h->stream) return;
    struct handshake **p=&t.head;while(*p!=h) p=&(*p)->next;
    *p=h->next;free(h);maybe_closed();
}
static void stream_closed(uv_handle_t *handle)
{
    struct handshake *h=handle->data;h->stream=NULL;raft_free(handle);maybe_free(h);
}
static void timer_closed(uv_handle_t *handle)
{ struct handshake *h=handle->data;h->timer_closed=true;maybe_free(h); }
static void complete(struct handshake *h,int status)
{
    if(h->done) return;
    h->done=true;uv_read_stop(h->stream);uv_timer_stop(&h->timer);
    uv_close((uv_handle_t *)&h->timer,timer_closed);
    if(status) {
        if(!t.closing) fprintf(stderr,"hive_guard: rejected Raft peer %llu: cluster identity/membership preface mismatch or transport failure (%d)\n",(unsigned long long)h->id,status);
        h->stream->data=h;uv_close((uv_handle_t *)h->stream,stream_closed);
        if(h->connected) h->connected(h->request,NULL,status);
    } else {
        uv_stream_t *stream=h->stream;stream->data=h->stream_data;h->stream=NULL;
        if(h->connected) h->connected(h->request,stream,0);
        else t.accepted(t.transport,h->id,h->address,stream);
    }
    /* Timer/stream close and write callbacks hold h until all have drained. */
}
static void timeout(uv_timer_t *timer) { complete(timer->data,RAFT_NOCONNECTION); }
static void allocated(uv_handle_t *handle,size_t suggested,uv_buf_t *buf)
{
    (void)suggested;struct handshake *h=handle->data;
    *buf=uv_buf_init((char *)h->received+h->length,PREFACE_SIZE-h->length);
}
static void received(uv_stream_t *stream,ssize_t n,const uv_buf_t *buf)
{
    (void)buf;struct handshake *h=stream->data;
    if(n<0) { complete(h,RAFT_NOCONNECTION);return; }
    h->length+=(size_t)n;
    if(h->length==PREFACE_SIZE) {
        uv_read_stop(stream);
        if(memcmp(h->received,t.preface,PREFACE_SIZE)) complete(h,RAFT_INVALID);
        else if(h->write_complete) complete(h,0);
    }
}
static void written(uv_write_t *req,int status)
{
    struct handshake *h=req->data;h->write_pending=false;h->write_complete=!status;
    if(!h->done) {
        if(status) complete(h,RAFT_NOCONNECTION);
        else if(h->length==PREFACE_SIZE) complete(h,0);
    }
    maybe_free(h);
}
static void discarded(uv_handle_t *handle) { raft_free(handle); }
static void handshake(uv_stream_t *stream,raft_id id,const char *address,
                      struct raft_uv_connect *request,raft_uv_connect_cb cb)
{
    struct handshake *h=calloc(1,sizeof(*h));
    if(!h) {
        uv_close((uv_handle_t *)stream,discarded);
        if(cb) cb(request,NULL,RAFT_NOMEM);
        return;
    }
    h->stream=stream;h->stream_data=stream->data;stream->data=h;
    h->id=id;snprintf(h->address,sizeof(h->address),"%s",address);
    h->request=request;h->connected=cb;
    h->next=t.head;t.head=h;
    if(uv_timer_init(t.loop,&h->timer)) {
        /* No timer handle exists; the close callback remains the owner. */
        h->timer_closed=true;h->done=true;
        uv_close((uv_handle_t *)stream,stream_closed);
        if(cb) cb(request,NULL,RAFT_NOMEM);
        return;
    }
    h->timer.data=h;h->write.data=h;
    if(t.closing || !peer(id,address)) { complete(h,RAFT_INVALID);return; }
    uv_timer_start(&h->timer,timeout,3000,0);
    uv_buf_t buf=uv_buf_init((char *)t.preface,PREFACE_SIZE);
    h->write_pending=true;
    int rc=uv_write(&h->write,stream,&buf,1,written);
    if(rc) {h->write_pending=false;complete(h,RAFT_NOCONNECTION);return;}
    if(uv_read_start(stream,allocated,received)) complete(h,RAFT_NOCONNECTION);
}
static void accepted(struct raft_uv_transport *transport,raft_id id,const char *address,uv_stream_t *stream)
{ (void)transport;handshake(stream,id,address,NULL,NULL); }
struct connection {
    struct raft_uv_connect wrapped;
    struct raft_uv_connect *original;raft_uv_connect_cb callback;
    raft_id id;char address[HG_CONFIG_ADDRESS_SIZE];
};
static void connected(struct raft_uv_connect *request,uv_stream_t *stream,int status)
{
    struct connection *c=(struct connection *)request;
    if(status) c->callback(c->original,NULL,status);
    else handshake(stream,c->id,c->address,c->original,c->callback);
    free(c);
}
static int connect_peer(struct raft_uv_transport *transport,struct raft_uv_connect *request,
                        raft_id id,const char *address,raft_uv_connect_cb cb)
{
    if(t.closing || !peer(id,address)) return RAFT_NOCONNECTION;
    struct connection *c=calloc(1,sizeof(*c));if(!c) return RAFT_NOMEM;
    c->original=request;c->callback=cb;c->id=id;strcpy(c->address,address);
    int rc=t.connect(transport,&c->wrapped,id,address,connected);
    if(rc) free(c);
    return rc;
}
static int listen_peers(struct raft_uv_transport *transport,raft_uv_accept_cb cb)
{ t.accepted=cb;return t.listen(transport,accepted); }
static void underlying_closed(struct raft_uv_transport *transport)
{ (void)transport;t.underlying_closed=true;maybe_closed(); }
static void close_peers(struct raft_uv_transport *transport,raft_uv_transport_close_cb cb)
{
    t.closing=true;t.closed=cb;
    for(struct handshake *h=t.head;h;h=h->next) complete(h,RAFT_CANCELED);
    t.close(transport,underlying_closed);
}
void hg_raft_transport_install(struct raft_uv_transport *transport,uv_loop_t *loop,
                              const struct hg_runtime_config *cfg,const uint8_t digest[32])
{
    t.transport=transport;t.loop=loop;t.self=cfg->node_id;t.count=cfg->raft_count;
    memcpy(t.peers,cfg->raft,cfg->raft_count*sizeof(*t.peers));
    memcpy(t.preface,"HGRP\0\11\0\0",8);memcpy(t.preface+8,digest,32);
    t.listen=transport->listen;t.connect=transport->connect;t.close=transport->close;
    transport->listen=listen_peers;transport->connect=connect_peer;transport->close=close_peers;
}
