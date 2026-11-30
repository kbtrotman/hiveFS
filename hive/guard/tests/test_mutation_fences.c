/* Real RocksDB, production functions, explicit rejection sentinels for SQL.
 * Supported proposals are separately exercised through real Raft processes. */
#include "../hive_guard_metadata.h"
#include "../hive_guard_consensus.h"
#include "../hive_guard_kv.h"
#include "../hive_guard_sql.h"
#include "../hive_guard_leasing.h"
#include "../hive_guard_segmentation.h"
#include "../hive_guard_mcl.h"
#include "../hive_guard_rebalance.h"
#include "raft_command_samples.h"
#include <assert.h>
const char *g_snapshot_dir="/not-opened";
const char *g_mysqldump_path="/not-executed";
const char *g_mysql_defaults_file="/not-opened";
const char *g_mysql_db_name="not-used";
static unsigned sql_calls;
int __wrap_mysql_query(MYSQL *db,const char *sql)
{(void)db;(void)sql;++sql_calls;return 1;}
int __wrap_mysql_real_query(MYSQL *db,const char *sql,unsigned long n)
{(void)db;(void)sql;(void)n;++sql_calls;return 1;}
MYSQL *__wrap_mysql_real_connect(MYSQL *db,const char *h,const char *u,const char *p,
 const char *name,unsigned port,const char *sock,unsigned long flags)
{(void)db;(void)h;(void)u;(void)p;(void)name;(void)port;(void)sock;(void)flags;++sql_calls;return NULL;}
int __wrap_mysql_commit(MYSQL *db){(void)db;++sql_calls;return 1;}
int __wrap_mysql_rollback(MYSQL *db){(void)db;++sql_calls;return 1;}
int main(int argc,char **argv)
{
    assert(argc==2);
    assert(!hifs_sql_runtime_blocked());
    MYSQL *invalid=(MYSQL *)(uintptr_t)1;
    assert(hifs_sql_query(invalid,"SELECT 1")!=0 && sql_calls==1);
    hifs_sql_disable_runtime();assert(hifs_sql_runtime_blocked());
    assert(hifs_sql_query(invalid,"UPDATE volume_inodes SET i_size=0")!=0);
    assert(hifs_sql_real_query(invalid,"DELETE FROM volume_dentries",26)!=0);
    assert(!hifs_sql_real_connect(invalid,NULL,NULL,NULL,NULL,0,NULL,0));
    assert(hifs_sql_commit(invalid)!=0 && hifs_sql_rollback(invalid)!=0);
    assert(!hifs_execute_query("UPDATE hive_api.settings SET settings_id=1",NULL));
    assert(!hifs_metadata_async_execute("UPDATE hive_api.settings SET settings_id=1"));
    assert(hg_sql_store_cluster_setting(NULL)==-EOPNOTSUPP);
    assert(hg_sql_update_token_entry(NULL)==-EOPNOTSUPP);
    assert(hg_sql_delete_token_entry(NULL)==-EOPNOTSUPP);
    assert(hg_sql_snapshot_take(invalid,1,1)==-EOPNOTSUPP);
    assert(hive_guard_apply_setting_update("fs_enable_tags","false",false)==-EOPNOTSUPP);
    assert(hive_guard_sock_start()==-EOPNOTSUPP);
    assert(hg_leasing_start(NULL,NULL)==-EOPNOTSUPP);
    assert(hg_leasing_apply_lease_make(NULL)==-EOPNOTSUPP);
    assert(hg_leasing_apply_lease_renew(NULL)==-EOPNOTSUPP);
    assert(hg_leasing_apply_lease_release(NULL)==-EOPNOTSUPP);
    assert(hive_recieve_data_plane()==-EOPNOTSUPP);
    assert(hive_seg_submit_single(NULL)==-EOPNOTSUPP);
    assert(hive_seg_submit_contig(NULL)==-EOPNOTSUPP);
    assert(hive_mcl_segment_persist_metadata(NULL)==-EOPNOTSUPP);
    assert(hifs_meta_map_commit(NULL,NULL,NULL)==-EOPNOTSUPP);
    assert(hg_rebal_on_node_add(1)==-EOPNOTSUPP);
    assert(hg_rebal_on_node_remove(1)==-EOPNOTSUPP);
    assert(hg_rebal_fix_hotspots(.8,.6)==-EOPNOTSUPP);
    assert(sql_calls==1);
    unsigned supported=0;
    for(size_t i=0;i<sizeof(sample_opcodes);++i) {
        struct RaftCmd cmd;sample_command(&cmd,sample_opcodes[i]);
        assert(hg_mutation_class(cmd.op_type));
        if(hg_mutation_enabled(cmd.op_type)) {++supported;assert(cmd.op_type==53 || cmd.op_type==54 || cmd.op_type==55 || cmd.op_type==56 || cmd.op_type==57 || cmd.op_type==58 || cmd.op_type==59 || cmd.op_type==60 || cmd.op_type==61 || cmd.op_type==62 || cmd.op_type==63 || cmd.op_type==64 || cmd.op_type==65);}
        else {struct hg_meta_result result;assert(hg_consensus_submit(&cmd,&result,NULL)==-EOPNOTSUPP);}
    }
    assert(supported==13 && !hg_mutation_enabled(255) && !hg_mutation_class(255));
    assert(hg_kv_init(argv[1])==0 && hg_meta_store_initialize()==0);
    uint8_t before[32],after[32];struct hg_meta_position pos;
    assert(hg_meta_store_digest(before,&pos)==0);
    struct hifs_inode_wire inode={0};inode.i_ino=htole64(7);
    struct hifs_volume_dentry dentry={.de_inode=7,.de_parent=1,.de_name_len=1,.de_name="x"};
    assert(hg_kv_put_volume_inode(1,&inode)==-EROFS);
    assert(hg_kv_put_volume_dentry(1,7,1,42,&dentry)==-EROFS);
    assert(hg_kv_delete_dentry_ptr(1,1,42)==-EROFS);
    assert(!hifs_volume_inode_store(1,&inode));
    assert(!hifs_volume_dentry_store(1,&dentry));
    assert(hg_meta_store_digest(after,&pos)==0 && !memcmp(before,after,32));
    assert(pos.index==0);
    hg_kv_shutdown();
    puts("PASS classified opcode coverage, managed direct-write/SQL fences and unsupported side-effect entry points");
}
