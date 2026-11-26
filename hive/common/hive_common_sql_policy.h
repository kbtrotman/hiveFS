/* Process-local SQL fence. Standalone provisioning retains its own SQL owner;
 * a managed guard disables all legacy SQL connections and execution once. */
#pragma once
#include <stdbool.h>
#include <mysql.h>
void hifs_sql_disable_runtime(void);
bool hifs_sql_runtime_blocked(void);
int hifs_sql_query(MYSQL *db,const char *sql);
int hifs_sql_real_query(MYSQL *db,const char *sql,unsigned long length);
MYSQL *hifs_sql_real_connect(MYSQL *db,const char *host,const char *user,const char *password,
    const char *database,unsigned int port,const char *socket,unsigned long flags);
int hifs_sql_commit(MYSQL *db);
int hifs_sql_rollback(MYSQL *db);
