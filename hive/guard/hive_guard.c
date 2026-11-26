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
#include "hive_guard_config.h"
#include "hive_guard_consensus.h"
#include "hive_guard_cluster.h"

const char *g_snapshot_dir = HIVE_GUARD_SNAPSHOT_BASE_DIR;
const char *g_mysqldump_path = "/usr/bin/mysqldump";
const char *g_mysql_defaults_file = "/etc/hivefs/mysql-backup.cnf";
const char *g_mysql_db_name = "hive_meta";

int hive_guard_server_main(void)
{
	const struct hg_runtime_config *cfg = hg_runtime_config_get();
    return cfg ? hg_development_run(cfg) : EXIT_FAILURE;
}

int main(int argc, char **argv)
{
	struct hg_runtime_config config;
	char error[512];
	if (hg_runtime_config_resolve(argc, argv, &config, error, sizeof(error))) {
		fprintf(stderr, "hive_guard: configuration rejected: %s\n", error);
		return EXIT_FAILURE;
	}
	if (config.action == HG_CONFIG_HELP) {
		hg_runtime_config_usage(stdout);
		return EXIT_SUCCESS;
	}
	if (hg_runtime_config_install(&config)) {
		fprintf(stderr, "hive_guard: cannot install startup configuration\n");
		return EXIT_FAILURE;
	}
	hg_runtime_config_print(hg_runtime_config_get(), stdout);
	if (config.action == HG_CONFIG_CHECK) {
		puts("Configuration valid; no storage was opened or modified.");
		return EXIT_SUCCESS;
	}
    if (config.action == HG_CONFIG_PREPARE_CLUSTER) {
        int rc=hg_cluster_prepare(&config);
        if(rc) fprintf(stderr,"hive_guard: cluster manifest preparation refused (%d)\n",rc);
        return rc ? EXIT_FAILURE : EXIT_SUCCESS;
    }
	return hg_development_run(&config);
}
