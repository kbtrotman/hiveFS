/* Test-only explicit wire fixtures; never linked into the guard. */
#pragma once
#include "hive_guard_fs_codec.h"
#include "hive_guard_fs_graph.h"
#include "hive_guard_allocation.h"
#include <assert.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
struct fixture_row { uint8_t key[HG_FS_MAX_KEY],value[HG_FS_MAX_VALUE];size_t kn,vn; };
struct fixture {struct fixture_row *owned;struct hg_snapshot_record *rows;size_t n,cap;};
static int row_order(const void *aa,const void *bb)
{
    const struct hg_snapshot_record *a=aa,*b=bb;size_t n=a->key_length<b->key_length?a->key_length:b->key_length;
    int c=memcmp(a->key,b->key,n);return c?c:(a->key_length>b->key_length)-(a->key_length<b->key_length);
}
static void fixture_init(struct fixture *f,size_t cap)
{*f=(struct fixture){.cap=cap};f->owned=calloc(cap,sizeof(*f->owned));f->rows=calloc(cap,sizeof(*f->rows));assert(f->owned && f->rows);}
static void fixture_close(struct fixture *f){free(f->owned);free(f->rows);memset(f,0,sizeof(*f));}
static void fixture_sort(struct fixture *f)
{
    for(size_t i=0;i<f->n;++i)f->rows[i]=(struct hg_snapshot_record){f->owned[i].key,f->owned[i].value,f->owned[i].kn,f->owned[i].vn};
    qsort(f->rows,f->n,sizeof(*f->rows),row_order);
}
static void fixture_add(struct fixture *f,struct hg_fs_record r)
{assert(f->n<f->cap);struct fixture_row *p=&f->owned[f->n++];assert(!hg_fs_record_encode(&r,p->key,sizeof(p->key),&p->kn,p->value,sizeof(p->value),&p->vn));}
static void fixture_put(uint8_t *p,uint64_t x,unsigned n){for(unsigned i=0;i<n;++i)p[i]=x>>(8*(n-i-1));}
static void fixture_counter(struct fixture *f,uint8_t kind,uint64_t origin,uint64_t last)
{
    assert(f->n<f->cap);struct fixture_row *r=&f->owned[f->n++];r->kn=33;r->vn=32;
    memcpy(r->key,"\0HGTX\1\4\0\30",9);
    struct hg_allocation_scope scope={kind,73,origin};assert(!hg_allocation_name(&scope,r->key+9));
    memcpy(r->value,"HGCT\0\1\0\0",8);fixture_put(r->value+8,kind==HG_ALLOC_VOLUME?1:12,8);
    fixture_put(r->value+16,UINT64_MAX,8);fixture_put(r->value+24,last,8);
}
static struct hg_fs_record fixture_inode(uint64_t v,uint64_t id,uint8_t type,uint64_t parent,uint64_t links,uint64_t subdirs)
{
    struct hg_fs_record r={.kind=HG_FS_INODE};r.u.inode=(struct hg_fs_inode){.oid={v,id},.type=type,
        .content=type==HG_FS_DIRECTORY?HG_FS_CONTENT_NONE:HG_FS_CONTENT_EMPTY,.has_parent=type==HG_FS_DIRECTORY,
        .parent=type==HG_FS_DIRECTORY?(struct hg_fs_oid){v,parent}:(struct hg_fs_oid){0},
        .mode=0755,.generation=1,.ordinary_links=links,.subdirectories=subdirs};return r;
}
static void fixture_edge(struct fixture *f,uint64_t v,uint64_t parent,uint64_t child,uint8_t type,const char *name)
{
    struct hg_fs_record r={.kind=HG_FS_DENTRY};r.u.entry=(struct hg_fs_entry){.parent={v,parent},.child={v,child},.child_type=type,.generation=1};
    r.u.entry.name.length=strlen(name);memcpy(r.u.entry.name.bytes,name,strlen(name));fixture_add(f,r);r.kind=HG_FS_ALIAS;fixture_add(f,r);
}
static void fixture_volume(struct fixture *f,uint64_t v,uint64_t subdirs)
{
    fixture_add(f,(struct hg_fs_record){.kind=HG_FS_VOLUME,.u.volume={v,{v,11},1}});
    fixture_add(f,fixture_inode(v,11,HG_FS_DIRECTORY,11,0,subdirs));
}
static void fixture_base(struct fixture *f)
{
    fixture_init(f,64);fixture_counter(f,HG_ALLOC_VOLUME,0,9);fixture_counter(f,HG_ALLOC_INODE,1,100);fixture_counter(f,HG_ALLOC_INODE,2,100);
    fixture_volume(f,1,1);fixture_volume(f,2,0);
    fixture_add(f,(struct hg_fs_record){.kind=HG_FS_ANCHOR,.u.anchor={73,{1,11},1}});
    fixture_add(f,fixture_inode(1,12,HG_FS_DIRECTORY,11,1,0));fixture_edge(f,1,11,12,HG_FS_DIRECTORY,"dir");
    fixture_add(f,fixture_inode(1,13,HG_FS_REGULAR,0,2,0));fixture_edge(f,1,11,13,HG_FS_REGULAR,"a");fixture_edge(f,1,12,13,HG_FS_REGULAR,"alias");
    fixture_add(f,fixture_inode(2,13,HG_FS_REGULAR,0,1,0));fixture_edge(f,2,11,13,HG_FS_REGULAR,"a");fixture_sort(f);
}
static size_t fixture_find(struct fixture *f,enum hg_fs_kind kind,uint64_t origin,uint64_t id,const char *name)
{
    for(size_t i=0;i<f->n;++i) {
        struct fixture_row *p=&f->owned[i];struct hg_fs_record r;
        if(hg_fs_record_decode(p->key,p->kn,p->value,p->vn,&r) || r.kind!=kind)continue;
        if(kind==HG_FS_VOLUME && r.u.volume.volume_id==origin)return i;
        if(kind==HG_FS_INODE && r.u.inode.oid.origin_volume_id==origin && r.u.inode.oid.inode_id==id)return i;
        if(kind==HG_FS_ANCHOR)return i;
        if((kind==HG_FS_DENTRY || kind==HG_FS_ALIAS) && r.u.entry.child.origin_volume_id==origin && r.u.entry.child.inode_id==id &&
            (!name || (r.u.entry.name.length==strlen(name) && !memcmp(r.u.entry.name.bytes,name,strlen(name)))))return i;
    }
    assert(!"fixture record missing");return 0;
}
static struct hg_fs_record fixture_read(struct fixture *f,size_t i)
{struct hg_fs_record r;struct fixture_row *p=&f->owned[i];assert(!hg_fs_record_decode(p->key,p->kn,p->value,p->vn,&r));return r;}
static void fixture_replace(struct fixture *f,size_t i,struct hg_fs_record r)
{struct fixture_row *p=&f->owned[i];assert(!hg_fs_record_encode(&r,p->key,sizeof(p->key),&p->kn,p->value,sizeof(p->value),&p->vn));fixture_sort(f);}
static void fixture_remove(struct fixture *f,size_t i)
{assert(i<f->n);memmove(f->owned+i,f->owned+i+1,(f->n-i-1)*sizeof(*f->owned));--f->n;fixture_sort(f);}
