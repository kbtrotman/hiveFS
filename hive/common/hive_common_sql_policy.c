#include "hive_common_sql_policy.h"
#include <errno.h>
#include <stddef.h>
#include <stdatomic.h>
static atomic_bool disabled;
void hifs_sql_disable_runtime(void) { atomic_store(&disabled,true); }
bool hifs_sql_runtime_blocked(void) { return atomic_load(&disabled); }
static bool reject(void)
{
    if(!hifs_sql_runtime_blocked())return false;
    errno=EOPNOTSUPP;return true;
}
int hifs_sql_query(MYSQL *db,const char *sql)
{ return reject()?1:mysql_query(db,sql); }
int hifs_sql_real_query(MYSQL *db,const char *sql,unsigned long length)
{ return reject()?1:mysql_real_query(db,sql,length); }
MYSQL *hifs_sql_real_connect(MYSQL *db,const char *host,const char *user,const char *password,
    const char *database,unsigned int port,const char *socket,unsigned long flags)
{ return reject()?NULL:mysql_real_connect(db,host,user,password,database,port,socket,flags); }
int hifs_sql_commit(MYSQL *db) { return reject()?1:mysql_commit(db); }
int hifs_sql_rollback(MYSQL *db) { return reject()?1:mysql_rollback(db); }
