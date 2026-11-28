#include "fs_graph_fixture.h"
#include <errno.h>
#include <time.h>
static void bad(struct fixture *f,const char *why)
{
    int rc=hg_fs_graph_validate(f->rows,f->n,73,NULL);
    if(rc>=0){fprintf(stderr,"unexpected acceptance: %s\n",why);abort();}
    fixture_close(f);
}
int main(void)
{
    struct fixture f;fixture_init(&f,1);struct hg_fs_graph_info info={.initialized=true};
    assert(!hg_fs_graph_validate(f.rows,0,73,&info) && !info.initialized);fixture_close(&f);
    fixture_init(&f,5);fixture_counter(&f,HG_ALLOC_VOLUME,0,1);fixture_volume(&f,1,0);
    fixture_add(&f,(struct hg_fs_record){.kind=HG_FS_ANCHOR,.u.anchor={73,{1,11},1}});fixture_sort(&f);
    assert(!hg_fs_graph_validate(f.rows,f.n,73,&info) && info.inodes==1);fixture_close(&f);
    fixture_init(&f,1);fixture_counter(&f,HG_ALLOC_VOLUME,0,9);fixture_sort(&f);
    assert(!hg_fs_graph_validate(f.rows,f.n,73,&info) && !info.initialized);fixture_close(&f);
    fixture_base(&f);assert(!hg_fs_graph_validate(f.rows,f.n,73,&info));
    assert(info.initialized && info.volumes==2 && info.inodes==5 && info.dentries==4 && info.aliases==4);fixture_close(&f);
    /* One missing record for each family, origins, root, anchor, primary/index. */
    const struct {enum hg_fs_kind k;uint64_t v,id;const char *name;} missing[]={
        {HG_FS_VOLUME,2,0,NULL},{HG_FS_INODE,1,11,NULL},{HG_FS_ANCHOR,0,0,NULL},
        {HG_FS_INODE,1,12,NULL},{HG_FS_INODE,1,13,NULL},
        {HG_FS_ALIAS,1,13,"a"},{HG_FS_DENTRY,1,13,"a"}};
    for(size_t i=0;i<sizeof(missing)/sizeof(*missing);++i){fixture_base(&f);fixture_remove(&f,fixture_find(&f,missing[i].k,missing[i].v,missing[i].id,missing[i].name));bad(&f,"missing graph relationship");}
    fixture_base(&f);size_t i=fixture_find(&f,HG_FS_ANCHOR,0,0,NULL);struct hg_fs_record r=fixture_read(&f,i);r.u.anchor.cluster_id=74;fixture_replace(&f,i,r);bad(&f,"foreign anchor");
    fixture_base(&f);i=fixture_find(&f,HG_FS_ANCHOR,0,0,NULL);r=fixture_read(&f,i);r.u.anchor.root.origin_volume_id=9;fixture_replace(&f,i,r);bad(&f,"missing governance root");
    fixture_base(&f);i=fixture_find(&f,HG_FS_ANCHOR,0,0,NULL);r=fixture_read(&f,i);r.u.anchor.cluster_id=74;fixture_add(&f,r);fixture_sort(&f);bad(&f,"duplicate anchors");
    fixture_base(&f);i=fixture_find(&f,HG_FS_ALIAS,1,13,"a");r=fixture_read(&f,i);++r.u.entry.generation;fixture_replace(&f,i,r);bad(&f,"alias generation mismatch");
    fixture_base(&f);i=fixture_find(&f,HG_FS_DENTRY,1,13,"a");r=fixture_read(&f,i);r.u.entry.child_type=HG_FS_DIRECTORY;fixture_replace(&f,i,r);
    i=fixture_find(&f,HG_FS_ALIAS,1,13,"a");r=fixture_read(&f,i);r.u.entry.child_type=HG_FS_DIRECTORY;fixture_replace(&f,i,r);bad(&f,"type hint");
    fixture_base(&f);i=fixture_find(&f,HG_FS_INODE,1,12,NULL);r=fixture_read(&f,i);r.u.inode.parent=(struct hg_fs_oid){1,13};fixture_replace(&f,i,r);bad(&f,"non-directory canonical parent");
    fixture_base(&f);i=fixture_find(&f,HG_FS_INODE,1,12,NULL);r=fixture_read(&f,i);r.u.inode.parent=(struct hg_fs_oid){2,11};fixture_replace(&f,i,r);bad(&f,"foreign directory parent");
    fixture_base(&f);fixture_edge(&f,1,11,12,HG_FS_DIRECTORY,"hardlink");fixture_sort(&f);bad(&f,"ordinary directory hardlink");
    fixture_base(&f);fixture_edge(&f,1,12,11,HG_FS_DIRECTORY,"root-alias");fixture_sort(&f);bad(&f,"protected root alias");
    fixture_base(&f);i=fixture_find(&f,HG_FS_INODE,1,13,NULL);r=fixture_read(&f,i);r.u.inode.ordinary_links=0;fixture_replace(&f,i,r);bad(&f,"unsupported zero-link lifecycle");
    fixture_base(&f);i=fixture_find(&f,HG_FS_INODE,1,11,NULL);r=fixture_read(&f,i);r.u.inode.subdirectories=2;fixture_replace(&f,i,r);bad(&f,"directory count");
    fixture_base(&f);i=fixture_find(&f,HG_FS_INODE,1,13,NULL);r=fixture_read(&f,i);r.u.inode.ordinary_links=3;fixture_replace(&f,i,r);bad(&f,"file count");
    fixture_base(&f);i=fixture_find(&f,HG_FS_DENTRY,2,13,"a");r=fixture_read(&f,i);r.u.entry.parent.origin_volume_id=1;fixture_replace(&f,i,r);
    i=fixture_find(&f,HG_FS_ALIAS,2,13,"a");r=fixture_read(&f,i);r.u.entry.parent.origin_volume_id=1;fixture_replace(&f,i,r);bad(&f,"foreign ordinary file alias");
    for(unsigned mode=0;mode<4;++mode){fixture_base(&f);if(mode==0)fixture_remove(&f,0);else if(mode==1)fixture_put(f.owned[0].value+24,1,8);else if(mode==2)fixture_put(f.owned[1].value+24,12,8);else fixture_put(f.owned[1].value+8,1,8);fixture_sort(&f);bad(&f,"missing/insufficient allocation authority or bad policy");}
    /* Cyclic ordinary directory component, with matching edges and counts, is
     * disconnected from otherwise valid roots. No repeated ancestor scanning. */
    fixture_base(&f);fixture_add(&f,fixture_inode(1,20,HG_FS_DIRECTORY,21,1,1));fixture_add(&f,fixture_inode(1,21,HG_FS_DIRECTORY,20,1,1));
    fixture_edge(&f,1,20,21,HG_FS_DIRECTORY,"x");fixture_edge(&f,1,21,20,HG_FS_DIRECTORY,"y");fixture_sort(&f);bad(&f,"cycle");
    fixture_base(&f);f.rows[0].value=NULL;bad(&f,"malformed row");
    fixture_base(&f);f.rows[1]=f.rows[0];bad(&f,"duplicate key");
    fixture_base(&f);i=fixture_find(&f,HG_FS_INODE,1,13,NULL);f.owned[i].key[5]=99;fixture_sort(&f);bad(&f,"unknown HGFS schema");
    fixture_base(&f);i=fixture_find(&f,HG_FS_INODE,1,13,NULL);f.owned[i].key[6]=99;fixture_sort(&f);bad(&f,"unknown HGFS kind");
    const size_t depth=40000;fixture_init(&f,3*depth+5);
    fixture_counter(&f,HG_ALLOC_VOLUME,0,100);fixture_counter(&f,HG_ALLOC_INODE,1,depth+100);fixture_volume(&f,1,1);
    fixture_add(&f,(struct hg_fs_record){.kind=HG_FS_ANCHOR,.u.anchor={73,{1,11},1}});
    for(size_t d=0;d<depth;++d){uint64_t id=12+d,parent=id-1;fixture_add(&f,fixture_inode(1,id,HG_FS_DIRECTORY,parent,1,d+1<depth?1:0));fixture_edge(&f,1,parent,id,HG_FS_DIRECTORY,"next");}
    fixture_sort(&f);clock_t start=clock();assert(!hg_fs_graph_validate(f.rows,f.n,73,&info));
    printf("PASS scale: %zu records, %zu-deep directory chain, %.3f CPU seconds\n",f.n,depth,(double)(clock()-start)/CLOCKS_PER_SEC);
    assert(hg_fs_graph_validate(f.rows,HG_SNAPSHOT_MAX_RECORDS+1,73,NULL)<0);fixture_close(&f);
    puts("PASS graph roots/anchor/origins/aliases/counts/cycles, counter authority/gaps, foreign and retained-state refusal, malformed/duplicate/version bounds");return 0;
}
