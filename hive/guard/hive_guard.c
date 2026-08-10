/**
 * HiveFS
 *
 * Hive Mind Filesystem
 * By K. B. Trotman
 * License: GNU GPL as of 2023
 *
 */

/*
 * Thin wrapper for the guard daemon entry point.
 *
 * Network client traffic belongs in hive_guard_tcp.c.
 * Storage-node inter-cluster traffic belongs in hive_guard_sn_tcp.c.
 * Local on-node setup socket traffic belongs in hive_guard_sock.c.
 */

#include "hive_guard.h"

const char *g_snapshot_dir = HIVE_GUARD_SNAPSHOT_BASE_DIR;
const char *g_mysqldump_path = "/usr/bin/mysqldump";
const char *g_mysql_defaults_file = "/etc/hivefs/mysql-backup.cnf";
const char *g_mysql_db_name = "hive_meta";

int hive_guard_server_main(void)
{
	return hive_guard_tcp_server_main();
}

int main(int argc, char **argv)
{
	(void)argc;
	(void)argv;
	return hive_guard_server_main();
}
