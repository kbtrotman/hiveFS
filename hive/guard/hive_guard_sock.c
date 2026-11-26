/**
 * HiveFS
 *
 * Hive Mind Filesystem
 * By K. B. Trotman
 * License: GNU GPL as of 2023
 *
 */

#include "../common/hive_common_sql_policy.h"
#include "hive_guard_sock.h"

#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <poll.h>
#include <pthread.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#include "hive_guard_sql.h"
#include "hive_guard_raft.h"
#include "hive_guard_auth.h"
#include "hive_guard_sn_tcp.h"
#include "../bootstrap/hive_bootstrap_sock.h"
#include "../common/hive_common_sql.h"
#include "../common/hive_common_sock.h"



struct hive_guard_sock_cluster_join {
	uint64_t cluster_id;
	uint64_t node_id;
	uint64_t min_nodes_req;
	char job_id[HIVE_JOB_ID_LEN];
	char cluster_name[GUARD_CLUSTER_NAME_LEN];
	char cluster_desc[GUARD_CLUSTER_DESC_LEN];
	char cluster_state[GUARD_SOCK_STATE_LEN];
	char join_token[GUARD_SOCK_TOKEN_LEN + 1];
	char user_id[GUARD_SOCK_UID_LEN];
};

#define GUARD_SOCK_TOKEN_ID_LEN 64
#define GUARD_SOCK_TOKEN_TYPE_LEN 32

struct guard_sock_token_request {
	uint64_t cluster_id;
	bool has_cluster_id;
	char bootstrap_token[GUARD_SOCK_TOKEN_LEN + 1];
	char first_boot_ts[GUARD_SOCK_TS_LEN];
	char tid[GUARD_SOCK_TOKEN_ID_LEN];
	char token_type[GUARD_SOCK_TOKEN_TYPE_LEN];
	char host_mid[GUARD_SOCK_UID_LEN];
	char issued_at[GUARD_SOCK_TS_LEN];
	char expires_at[GUARD_SOCK_TS_LEN];
	char approved_at[GUARD_SOCK_TS_LEN];
	char approved_by[GUARD_SOCK_UID_LEN];
};

static void guard_sock_copy_field(char *dst, size_t dst_len,
			  const char *value, const char *fallback);
static void guard_sock_send_status_response(int fd);
static void guard_sock_send_token_response(int fd, const char *token,
				      const struct hive_guard_token_metadata *meta);

char g_status_message[64] = "IDLE";
unsigned int g_status_percent = 0;
char g_config_state[16] = "IDLE";
enum bootstrap_request_type g_pending_request_type = BOOTSTRAP_REQ_UNKNOWN;
struct hive_bootstrap_config hbc;

void bootstrap_status_update(const char *message, unsigned int percent,
			     const char *state)
{
	if (percent > 100)
		percent = 100;
	if (!message || !*message)
		message = "IDLE";
	guard_sock_copy_field(g_status_message, sizeof(g_status_message),
			      message, "IDLE");
	g_status_percent = percent;
	if (state && *state)
		guard_sock_copy_field(g_config_state, sizeof(g_config_state),
				      state, "IDLE");
	else if (!g_config_state[0])
		guard_sock_copy_field(g_config_state, sizeof(g_config_state),
				      "IDLE", "IDLE");
}

int hive_guard_apply_setting_update(const char *key,
				    const char *value,
				    bool via_raft)
{
    if(hifs_sql_runtime_blocked()) { errno=EOPNOTSUPP; return -EOPNOTSUPP; }
	if (!hg_guard_setting_key_is_valid(key) ||
	    !hg_guard_setting_value_is_valid(value)) {
		return -EINVAL;
	}

	struct RaftClusterSetting setting = {
		.cluster_id = hbc.cluster_id,
		.flags = 0,
	};
	hifs_safe_strcpy(setting.key, sizeof(setting.key), key);
	hifs_safe_strcpy(setting.value, sizeof(setting.value), value);

	if (via_raft && hg_guard_local_can_write()) {
		struct RaftCmd cmd = {
			.op_type = HG_OP_PUT_SETTING,
			.u.setting = setting,
		};
		return hg_raft_submit_cmd_sync(&cmd, NULL);
	}

	return hg_guard_setting_store(&setting);
}

static pthread_t g_guard_sock_thread;
static volatile int g_guard_sock_stop = 0;
static bool g_guard_sock_thread_running = false;
static int g_guard_sock_listener = -1;
static char g_guard_sock_path[sizeof(((struct sockaddr_un *)0)->sun_path)] =
	HIVE_GUARD_SOCK_PATH;

static const char *json_escape_string(const char *src, char *dst, size_t dst_sz)
{
	size_t j = 0;

	if (!dst || dst_sz == 0)
		return "";
	if (!src)
		src = "";
	for (size_t i = 0; src[i] && j + 2 < dst_sz; ++i) {
		unsigned char c = (unsigned char)src[i];

		switch (c) {
		case '"':
		case '\\':
			dst[j++] = '\\';
			dst[j++] = (char)c;
			break;
		case '\n':
			dst[j++] = '\\';
			dst[j++] = 'n';
			break;
		case '\r':
			dst[j++] = '\\';
			dst[j++] = 'r';
			break;
		case '\t':
			dst[j++] = '\\';
			dst[j++] = 't';
			break;
		default:
			if (c < 0x20) {
				if (j + 6 >= dst_sz)
					goto done;
				int n = snprintf(dst + j, dst_sz - j, "\\u%04x", c);
				if (n <= 0)
					goto done;
				j += (size_t)n;
			} else {
				dst[j++] = (char)c;
			}
			break;
		}
		if (j >= dst_sz - 1)
			break;
	}
done:
	dst[j] = '\0';
	return dst;
}

static const char *json_number_or_null(char *buf, size_t buf_sz, uint64_t value)
{
	if (!buf || buf_sz == 0)
		return "null";
	if (value == 0) {
		buf[0] = '\0';
		return "null";
	}
	snprintf(buf, buf_sz, "%llu", (unsigned long long)value);
	return buf;
}

static const char *json_string_or_null(const char *src, char *buf, size_t buf_sz)
{
	if (!buf || buf_sz < 3)
		return "null";
	if (!src || !*src)
		return "null";
	buf[0] = '"';
	json_escape_string(src, buf + 1, buf_sz - 2);
	size_t len = strlen(buf + 1);
	if (len > buf_sz - 3)
		len = buf_sz - 3;
	buf[1 + len] = '"';
	buf[2 + len] = '\0';
	return buf;
}

static const char *default_state(const char *state, const char *fallback)
{
	return (state && *state) ? state : fallback;
}

static void guard_sock_copy_field(char *dst, size_t dst_len,
				  const char *value, const char *fallback)
{
	const char *src = (value && *value) ? value : fallback;

	if (!dst || dst_len == 0)
		return;
	if (!src)
		src = "";
	hifs_safe_strcpy(dst, dst_len, src);
}

static int guard_sock_ensure_directory(const char *path)
{
	if (!path || !*path)
		return -EINVAL;
	if (mkdir(path, 0755) == 0 || errno == EEXIST)
		return 0;
	fprintf(stderr,
		"hive_guard_sock: mkdir(%s) failed: %s\n",
		path, strerror(errno));
	return -errno;
}

static unsigned int guard_sock_progress_percent(const char *progress)
{
	if (!progress || !*progress)
		return 0;
	errno = 0;
	char *end = NULL;
	unsigned long val = strtoul(progress, &end, 10);

	if (end == progress || errno == ERANGE)
		return 0;
	if (val > 100)
		val = 100;
	return (unsigned int)val;
}

static int guard_sock_send_all(int fd, const char *buf, size_t len)
{
	size_t done = 0;

	while (done < len) {
		ssize_t written = write(fd, buf + done, len - done);

		if (written < 0) {
			if (errno == EINTR)
				continue;
			return -1;
		}
		done += (size_t)written;
	}
	return 0;
}

int hive_guard_request_node_cert(const struct hive_storage_node *node,
				 const char *key_path,
				 const char *csr_path,
				 const char *cert_path)
{
    if(hifs_sql_runtime_blocked()) {errno=EOPNOTSUPP;return -EOPNOTSUPP;}
	if (!node || !key_path || !csr_path || !cert_path)
		return -1;

	int fd = socket(AF_UNIX, SOCK_STREAM, 0);

	if (fd < 0)
		return -1;

	struct sockaddr_un addr;

	memset(&addr, 0, sizeof(addr));
	addr.sun_family = AF_UNIX;
	strncpy(addr.sun_path,
		HIVE_CERTMONGER_SOCK_PATH,
		sizeof(addr.sun_path) - 1);
	if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
		int saved = errno;

		close(fd);
		errno = saved;
		return -1;
	}

	const char *cn = (node->name[0] != '\0') ? node->name : node->uid;
	const char *serial = (node->serial[0] != '\0') ? node->serial : node->uid;
	char request[1024];
	int written = snprintf(request, sizeof(request),
			       "REQUEST_NODE_CERT\ncn=%s\nuid=%s\nserial=%s\nkey=%s\ncsr=%s\ncert=%s\n\n",
			       cn,
			       node->uid,
			       serial,
			       key_path,
			       csr_path,
			       cert_path);
	if (written < 0 || (size_t)written >= sizeof(request)) {
		close(fd);
		errno = EMSGSIZE;
		return -1;
	}
	if (guard_sock_send_all(fd, request, (size_t)written) != 0) {
		int saved = errno;

		close(fd);
		errno = saved;
		return -1;
	}

	struct pollfd pfd = {
		.fd = fd,
		.events = POLLIN,
	};
	int poll_rc = poll(&pfd, 1, 200);

		if (poll_rc > 0 && (pfd.revents & POLLIN)) {
			char buf[256];
			ssize_t r = read(fd, buf, sizeof(buf));
			if (r < 0)
				hifs_warning("hive_guard_sock: read certmonger response failed: %s",
					     strerror(errno));
		}

	close(fd);
	return 0;
}

int hive_guard_distribute_node_tokens(const struct hive_guard_join_context *ctx)
{
    if(hifs_sql_runtime_blocked()) { errno=EOPNOTSUPP; return -EOPNOTSUPP; }
	char *token = NULL;
	char *pub_key = NULL;
	char *pub_field = NULL;
	char *json = NULL;
	char *uid_sql = NULL;
	MYSQL_RES *res = NULL;
	int rc = -1;

	if (!ctx || !ctx->machine_uid || !*ctx->machine_uid || !sqldb.conn)
		return -1;

	size_t uid_len = strlen(ctx->machine_uid);
	size_t uid_sql_len = uid_len * 2 + 1;

	uid_sql = malloc(uid_sql_len);
	if (!uid_sql)
		goto cleanup;
	mysql_real_escape_string(sqldb.conn, uid_sql, ctx->machine_uid,
				 (unsigned long)uid_len);

	char sql[512];
	int written = snprintf(sql, sizeof(sql),
			       SQL_HOST_TOKEN_SELECT_NODE_JOIN_LATEST,
			       uid_sql);
	if (written < 0 || (size_t)written >= sizeof(sql))
		goto cleanup;
	if (hifs_sql_real_query(sqldb.conn, sql, (unsigned long)written) != 0) {
		fprintf(stderr,
			"hive_guard_sock: failed to fetch node join token: %s\n",
			mysql_error(sqldb.conn));
		goto cleanup;
	}
	res = mysql_store_result(sqldb.conn);
	if (!res) {
		if (mysql_field_count(sqldb.conn) != 0)
			fprintf(stderr,
				"hive_guard_sock: node token store_result failed: %s\n",
				mysql_error(sqldb.conn));
		goto cleanup;
	}
	MYSQL_ROW row = mysql_fetch_row(res);
	if (row && row[0])
		token = strdup(row[0]);
	mysql_free_result(res);
	res = NULL;
	if (!token) {
		fprintf(stderr,
			"hive_guard_sock: no valid join token found for machine %s\n",
			ctx->machine_uid);
		goto cleanup;
	}

	written = snprintf(sql, sizeof(sql),
			   SQL_HOST_AUTH_SELECT_APPROVED_PUBKEY,
			   uid_sql);
	if (written < 0 || (size_t)written >= sizeof(sql))
		goto cleanup;
	if (hifs_sql_real_query(sqldb.conn, sql, (unsigned long)written) != 0) {
		fprintf(stderr,
			"hive_guard_sock: failed to fetch node public key: %s\n",
			mysql_error(sqldb.conn));
		goto cleanup;
	}
	res = mysql_store_result(sqldb.conn);
	if (!res) {
		if (mysql_field_count(sqldb.conn) != 0)
			fprintf(stderr,
				"hive_guard_sock: node pubkey store_result failed: %s\n",
				mysql_error(sqldb.conn));
		goto cleanup;
	}
	row = mysql_fetch_row(res);
	if (row && row[0])
		pub_key = strdup(row[0]);
	mysql_free_result(res);
	res = NULL;
	if (!pub_key) {
		fprintf(stderr,
			"hive_guard_sock: no public key found for machine %s\n",
			ctx->machine_uid);
		goto cleanup;
	}

	size_t pub_buf_len = strlen(pub_key) * 2 + 3;
	if (pub_buf_len < 64)
		pub_buf_len = 64;
	pub_field = malloc(pub_buf_len);
	if (!pub_field)
		goto cleanup;

	char node_id_buf[32];
	char cluster_id_buf[32];
	char token_field[256];
	char ts_field[128];
	char config_status_field[64];
	char config_progress_field[64];
	char config_msg_field[256];
	char hive_version_field[64];
	char hive_patch_field[64];
	char cluster_state_buf[32];
	char database_state_buf[32];
	char kv_state_buf[32];
	char cont1_state_buf[32];
	char cont2_state_buf[32];
	char cduid_field[GUARD_SOCK_UID_LEN * 2];
	char job_id_field[HIVE_JOB_ID_LEN * 2];

	const char *node_id_json =
		json_number_or_null(node_id_buf, sizeof(node_id_buf),
				    ctx->node_id);
	const char *cluster_id_json =
		json_number_or_null(cluster_id_buf, sizeof(cluster_id_buf),
				    ctx->cluster_id);
	const char *token_json =
		json_string_or_null(token, token_field, sizeof(token_field));
	const char *pub_json =
		json_string_or_null(pub_key, pub_field, pub_buf_len);
	const char *first_boot_json = json_string_or_null(ctx->first_boot_ts,
							  ts_field,
							  sizeof(ts_field));
	const char *config_status_json = json_string_or_null(
		ctx->config_status, config_status_field,
		sizeof(config_status_field));
	const char *config_progress_json = json_string_or_null(
		ctx->config_progress, config_progress_field,
		sizeof(config_progress_field));
	const char *config_msg_json = json_string_or_null(
		ctx->config_message, config_msg_field, sizeof(config_msg_field));
	const char *hive_version_json = json_string_or_null(
		ctx->hive_version, hive_version_field,
		sizeof(hive_version_field));
	const char *hive_patch_json = json_string_or_null(
		ctx->hive_patch_level, hive_patch_field,
		sizeof(hive_patch_field));
	const char *cduid_json = json_string_or_null(
		ctx->cduid, cduid_field, sizeof(cduid_field));
	const char *job_id_json = json_string_or_null(
		ctx->job_id, job_id_field, sizeof(job_id_field));

	json_escape_string(default_state(ctx->cluster_state, "unconfigured"),
			   cluster_state_buf, sizeof(cluster_state_buf));
	json_escape_string(default_state(ctx->database_state, "configured"),
			   database_state_buf, sizeof(database_state_buf));
	json_escape_string(default_state(ctx->kv_state, "configured"),
			   kv_state_buf, sizeof(kv_state_buf));
	json_escape_string(default_state(ctx->cont1_state, "configured"),
			   cont1_state_buf, sizeof(cont1_state_buf));
	json_escape_string(default_state(ctx->cont2_state, "configured"),
			   cont2_state_buf, sizeof(cont2_state_buf));

	size_t json_cap = 1024 +
			  strlen(pub_json) + strlen(token_json) +
			  strlen(config_status_json) +
			  strlen(config_progress_json) +
			  strlen(config_msg_json) +
			  strlen(hive_version_json) +
			  strlen(hive_patch_json) +
			  strlen(cduid_json) +
			  strlen(job_id_json);
	json = malloc(json_cap);
	if (!json)
		goto cleanup;

	int json_len = snprintf(
		json, json_cap,
		"{\"command\":\"join_sec\","
		"\"hive_version\":%s,"
		"\"hive_patch_level\":%s,"
		"\"node_id\":%s,"
		"\"cluster_id\":%s,"
		"\"job_id\":%s,"
		"\"cluster_state\":\"%s\","
		"\"database_state\":\"%s\","
		"\"kv_state\":\"%s\","
		"\"cont1_state\":\"%s\","
		"\"cont2_state\":\"%s\","
		"\"min_nodes_req\":%llu,"
		"\"bootstrap_token\":%s,"
		"\"first_boot_ts\":%s,"
		"\"config_status\":%s,"
		"\"config_progress\":%s,"
		"\"config_msg\":%s,"
		"\"cduid\":%s,"
		"\"pub_key\":%s}\n",
		hive_version_json,
		hive_patch_json,
		node_id_json,
		cluster_id_json,
		job_id_json,
		cluster_state_buf,
		database_state_buf,
		kv_state_buf,
		cont1_state_buf,
		cont2_state_buf,
		(unsigned long long)ctx->min_nodes_required,
		token_json,
		first_boot_json,
		config_status_json,
		config_progress_json,
		config_msg_json,
		cduid_json,
		pub_json);
	if (json_len < 0 || (size_t)json_len >= json_cap)
		goto cleanup;

	int fd = socket(AF_UNIX, SOCK_STREAM, 0);
	if (fd < 0)
		goto cleanup;

	struct sockaddr_un addr;
	memset(&addr, 0, sizeof(addr));
	addr.sun_family = AF_UNIX;
	strncpy(addr.sun_path, HIVE_GUARD_SOCK_PATH,
		sizeof(addr.sun_path) - 1);
	if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
		fprintf(stderr,
			"hive_guard_sock: failed to connect to control socket %s: %s\n",
			addr.sun_path, strerror(errno));
		close(fd);
		goto cleanup;
	}

	size_t remaining = (size_t)json_len;
	const char *cursor = json;
	while (remaining > 0) {
		ssize_t wr = send(fd, cursor, remaining, 0);
		if (wr < 0) {
			if (errno == EINTR)
				continue;
			fprintf(stderr,
				"hive_guard_sock: failed to send join_sec payload: %s\n",
				strerror(errno));
			close(fd);
			goto cleanup;
		}
		if (wr == 0) {
			fprintf(stderr,
				"hive_guard_sock: control socket closed during send\n");
			close(fd);
			goto cleanup;
		}
		cursor += wr;
		remaining -= (size_t)wr;
	}
	close(fd);
	rc = 0;

cleanup:
	if (res)
		mysql_free_result(res);
	free(json);
	free(pub_field);
	free(pub_key);
	free(token);
	free(uid_sql);
	return rc;
}

int hive_guard_apply_storage_node_update(const struct hive_guard_storage_update_cmd *cmd)
{
    if(hifs_sql_runtime_blocked()) { errno=EOPNOTSUPP; return -EOPNOTSUPP; }
	if (!cmd)
		return -EINVAL;

	hifs_notice("hive_guard_sock: storage node update cluster=%llu node=%llu",
		    (unsigned long long)cmd->cluster_id,
		    (unsigned long long)cmd->node_id);
	if (!hifs_load_storage_nodes())
		hifs_warning("hive_guard_sock: unable to refresh storage nodes");
	return 0;
}

static inline const char *guard_sock_skip_ws(const char *p)
{
	while (p && *p && isspace((unsigned char)*p))
		++p;
	return p;
}

static const char *guard_sock_find_key(const char *json, const char *key,
				       size_t *needle_len_out)
{
	char needle[64];
	size_t klen;
	int n;

	if (!json || !key)
		return NULL;
	klen = strlen(key);
	if (klen + 3 > sizeof(needle))
		return NULL;
	n = snprintf(needle, sizeof(needle), "\"%s\"", key);
	if (n < 0 || (size_t)n >= sizeof(needle))
		return NULL;
	if (needle_len_out)
		*needle_len_out = (size_t)n;
	return strstr(json, needle);
}

static bool guard_sock_parse_string_value(const char *json, const char *key,
					  char *out, size_t out_len)
{
	size_t needle_len = 0;
	const char *p = guard_sock_find_key(json, key, &needle_len);

	if (!out || out_len == 0) {
		return false;
	}
	if (!p) {
		out[0] = '\0';
		return false;
	}
	p += needle_len;
	p = guard_sock_skip_ws(p);
	if (*p != ':') {
		out[0] = '\0';
		return false;
	}
	p = guard_sock_skip_ws(p + 1);
	if (*p != '"') {
		out[0] = '\0';
		return false;
	}
	++p;
	const char *start = p;
	while (*p && *p != '"')
		++p;
	size_t len = (size_t)(p - start);
	if (len >= out_len)
		len = out_len - 1;
	memcpy(out, start, len);
	out[len] = '\0';
	return true;
}

static bool guard_sock_parse_string_or_null(const char *json, const char *key,
					    char *out, size_t out_len,
					    bool *has_value)
{
	size_t needle_len = 0;
	const char *p = guard_sock_find_key(json, key, &needle_len);

	if (!p || !out || !out_len)
		return false;
	p += needle_len;
	p = guard_sock_skip_ws(p);
	if (*p != ':')
		return false;
	p = guard_sock_skip_ws(p + 1);
	if (strncmp(p, "null", 4) == 0) {
		out[0] = '\0';
		if (has_value)
			*has_value = false;
		return true;
	}
	if (*p != '"')
		return false;
	++p;
	const char *start = p;
	while (*p && *p != '"')
		++p;
	size_t len = (size_t)(p - start);
	if (len >= out_len)
		len = out_len - 1;
	memcpy(out, start, len);
	out[len] = '\0';
	if (has_value)
		*has_value = true;
	return true;
}

static bool guard_sock_value_is_null(const char *json, const char *key)
{
	size_t needle_len = 0;
	const char *p = guard_sock_find_key(json, key, &needle_len);

	if (!p)
		return false;
	p += needle_len;
	p = guard_sock_skip_ws(p);
	if (*p != ':')
		return false;
	p = guard_sock_skip_ws(p + 1);
	return strncmp(p, "null", 4) == 0;
}

static bool guard_sock_parse_u64_value(const char *json, const char *key,
				       uint64_t *out)
{
	size_t needle_len = 0;
	const char *p = guard_sock_find_key(json, key, &needle_len);

	if (!p || !out)
		return false;
	p += needle_len;
	p = guard_sock_skip_ws(p);
	if (*p != ':')
		return false;
	p = guard_sock_skip_ws(p + 1);

	errno = 0;
	char *end = NULL;
	unsigned long long v = strtoull(p, &end, 10);
	if (p == end || errno == ERANGE)
		return false;
	*out = (uint64_t)v;
	return true;
}

static bool guard_sock_parse_join_request(const char *json,
					  struct hive_guard_sock_join_sec *out)
{
	char command[32];

	if (!json || !out)
		return false;
	memset(out, 0, sizeof(*out));
	if (!guard_sock_parse_string_value(json, "command",
					   command, sizeof(command)))
		return false;
	if (strcmp(command, "join_sec") != 0 &&
	    strcmp(command, "node_join") != 0)
		return false;
	strncpy(out->action, command, sizeof(out->action) - 1);
	if (!guard_sock_parse_u64_value(json, "cluster_id",
					&out->cluster_id))
		return false;
	if (!guard_sock_parse_u64_value(json, "node_id", &out->node_id))
		return false;
	guard_sock_parse_u64_value(json, "min_nodes_req",
				   &out->min_nodes_req);
	guard_sock_parse_string_value(json, "cluster_name",
				      out->cluster_name,
				      sizeof(out->cluster_name));
	guard_sock_parse_string_value(json, "cluster_desc",
				      out->cluster_desc,
				      sizeof(out->cluster_desc));
	guard_sock_parse_string_value(json, "job_id",
				      out->job_id,
				      sizeof(out->job_id));
	guard_sock_parse_string_value(json, "cluster_state",
				      out->cluster_state,
				      sizeof(out->cluster_state));
	guard_sock_parse_string_value(json, "database_state",
				      out->database_state,
				      sizeof(out->database_state));
	guard_sock_parse_string_value(json, "kv_state",
				      out->kv_state,
				      sizeof(out->kv_state));
	guard_sock_parse_string_value(json, "cont1_state",
				      out->cont1_state,
				      sizeof(out->cont1_state));
	guard_sock_parse_string_value(json, "cont2_state",
				      out->cont2_state,
				      sizeof(out->cont2_state));
	guard_sock_parse_string_value(json, "bootstrap_token",
				      out->bootstrap_token,
				      sizeof(out->bootstrap_token));
	guard_sock_parse_string_value(json, "first_boot_ts",
				      out->first_boot_ts,
				      sizeof(out->first_boot_ts));
	guard_sock_parse_string_value(json, "config_status",
				      out->config_status,
				      sizeof(out->config_status));
	guard_sock_parse_string_value(json, "config_progress",
				      out->config_progress,
				      sizeof(out->config_progress));
	guard_sock_parse_string_value(json, "config_msg",
				      out->config_msg,
				      sizeof(out->config_msg));
	guard_sock_parse_string_value(json, "hive_version",
				      out->hive_version,
				      sizeof(out->hive_version));
	guard_sock_parse_string_value(json, "hive_patch_level",
				      out->hive_patch_level,
				      sizeof(out->hive_patch_level));
	guard_sock_parse_string_value(json, "pub_key",
				      out->pub_key,
				      sizeof(out->pub_key));
	guard_sock_parse_string_value(json, "cduid",
				      out->cduid,
				      sizeof(out->cduid));
	guard_sock_parse_string_value(json, "user_id",
				      out->user_id,
				      sizeof(out->user_id));
	if (!out->user_id[0]) {
		uint64_t user_id_val = 0;
		if (guard_sock_parse_u64_value(json, "user_id",
					       &user_id_val)) {
			snprintf(out->user_id, sizeof(out->user_id),
				 "%llu", (unsigned long long)user_id_val);
		}
	}
	return true;
}

static bool guard_sock_parse_cluster_join(const char *json,
					  struct hive_guard_sock_cluster_join *out)
{
	char command[32];

	if (!json || !out)
		return false;
	memset(out, 0, sizeof(*out));
	if (!guard_sock_parse_string_value(json, "command",
					   command, sizeof(command)))
		return false;
	if (strcmp(command, "cluster_join") != 0)
		return false;
	if (!guard_sock_parse_u64_value(json, "cluster_id",
					&out->cluster_id))
		return false;
	guard_sock_parse_u64_value(json, "node_id", &out->node_id);
	guard_sock_parse_u64_value(json, "min_nodes_req",
				   &out->min_nodes_req);
	guard_sock_parse_string_value(json, "cluster_name",
				      out->cluster_name,
				      sizeof(out->cluster_name));
	guard_sock_parse_string_value(json, "cluster_desc",
				      out->cluster_desc,
				      sizeof(out->cluster_desc));
	guard_sock_parse_string_value(json, "job_id",
				      out->job_id,
				      sizeof(out->job_id));
	guard_sock_parse_string_value(json, "cluster_state",
				      out->cluster_state,
				      sizeof(out->cluster_state));
	guard_sock_parse_string_value(json, "join_token",
				      out->join_token,
				      sizeof(out->join_token));
	guard_sock_parse_string_value(json, "user_id",
				      out->user_id,
				      sizeof(out->user_id));
	if (!out->user_id[0]) {
		uint64_t user_id_val = 0;
		if (guard_sock_parse_u64_value(json, "user_id",
					       &user_id_val)) {
			snprintf(out->user_id, sizeof(out->user_id),
				 "%llu", (unsigned long long)user_id_val);
		}
	}
	return true;
}

static bool guard_sock_try_handle_status_request(int fd, const char *json)
{
	char command[32];
	char state[32];
	char message[128];
	char progress[32];

	if (!guard_sock_parse_string_value(json, "command",
					   command, sizeof(command)))
		return false;
	if (strcmp(command, "status") != 0)
		return false;
	state[0] = '\0';
	message[0] = '\0';
	progress[0] = '\0';
	guard_sock_parse_string_value(json, "config_status",
				      state, sizeof(state));
	guard_sock_parse_string_value(json, "config_msg",
				      message, sizeof(message));
	guard_sock_parse_string_value(json, "config_progress",
				      progress, sizeof(progress));
	if (state[0] || message[0] || progress[0]) {
		unsigned int percent = guard_sock_progress_percent(progress);

		bootstrap_status_update(message[0] ? message : "IDLE",
					percent,
					state[0] ? state : "IDLE");
	}
	guard_sock_send_status_response(fd);
	return true;
}

static int guard_sock_handle_node_join(const struct hive_guard_sock_join_sec *req)
{
	struct hive_storage_node local;

	if (!req)
		return -EINVAL;
	if (!hifs_get_local_node_identity(&local))
		return -EIO;
	if (!local.guard_port)
		local.guard_port = hifs_local_guard_port();
	if (!local.stripe_port)
		local.stripe_port = local.guard_port;
	local.last_heartbeat = (uint64_t)time(NULL);

	hbc.cluster_id = req->cluster_id;
	hbc.storage_node_id = (uint32_t)req->node_id;
	hbc.min_nodes_req = req->min_nodes_req;
	guard_sock_copy_field(hbc.job_id, sizeof(hbc.job_id),
			      req->job_id, "");
	guard_sock_copy_field(hbc.cluster_state, sizeof(hbc.cluster_state),
			      req->cluster_state, "unconfigured");
	guard_sock_copy_field(hbc.database_state, sizeof(hbc.database_state),
			      req->database_state, "configured");
	guard_sock_copy_field(hbc.kv_state, sizeof(hbc.kv_state),
			      req->kv_state, "configured");
	guard_sock_copy_field(hbc.cont1_state, sizeof(hbc.cont1_state),
			      req->cont1_state, "configured");
	guard_sock_copy_field(hbc.cont2_state, sizeof(hbc.cont2_state),
			      req->cont2_state, "configured");
	guard_sock_copy_field(hbc.bootstrap_token, sizeof(hbc.bootstrap_token),
			      req->bootstrap_token, "");
	guard_sock_copy_field(hbc.first_boot_ts, sizeof(hbc.first_boot_ts),
			      req->first_boot_ts, "");
	guard_sock_copy_field(hbc.storage_node_name,
			      sizeof(hbc.storage_node_name),
			      local.name, "");
	guard_sock_copy_field(hbc.storage_node_address,
			      sizeof(hbc.storage_node_address),
			      local.address, "");
	guard_sock_copy_field(hbc.storage_node_uid,
			      sizeof(hbc.storage_node_uid),
			      local.uid, "");
	guard_sock_copy_field(hbc.storage_node_cduid,
			      sizeof(hbc.storage_node_cduid),
			      req->cduid, "");
	guard_sock_copy_field(hbc.storage_node_serial,
			      sizeof(hbc.storage_node_serial),
			      local.serial, "");
	hbc.storage_node_guard_port = local.guard_port;
	hbc.storage_node_stripe_port = local.stripe_port;
	hbc.storage_node_last_heartbeat = local.last_heartbeat;
	hbc.storage_node_fenced = 1;

	g_status_percent = guard_sock_progress_percent(req->config_progress);
	guard_sock_copy_field(g_config_state, sizeof(g_config_state),
			      req->config_status, "IDLE");
	guard_sock_copy_field(g_status_message, sizeof(g_status_message),
			      req->config_msg, "");

	enum bootstrap_request_type prev = g_pending_request_type;

	g_pending_request_type = BOOTSTRAP_REQ_NODE_JOIN;
	int rc = update_node_for_add(&local);
	g_pending_request_type = prev;
	return rc;
}

static int guard_sock_handle_cluster_join(const struct hive_guard_sock_cluster_join *req)
{
	if (!req)
		return -EINVAL;
	uint16_t min_nodes = (uint16_t)(req->min_nodes_req
						? req->min_nodes_req : 1);

	hbc.cluster_id = req->cluster_id;
	hbc.storage_node_id = req->node_id ? (uint32_t)req->node_id : 1U;
	hbc.min_nodes_req = min_nodes;
	guard_sock_copy_field(hbc.job_id, sizeof(hbc.job_id),
			      req->job_id, "");
	guard_sock_copy_field(hbc.cluster_state, sizeof(hbc.cluster_state),
			      req->cluster_state, "configuring");
	guard_sock_copy_field(hbc.bootstrap_token,
			      sizeof(hbc.bootstrap_token),
			      req->join_token, "");
	bootstrap_status_update("cluster_config: processing",
				25, "OP_PENDING");
	if (!hifs_persist_cluster_record(req->cluster_id,
					 req->cluster_name,
					 req->cluster_desc,
					 min_nodes)) {
		bootstrap_status_update(
			"cluster_config: cluster persist failed",
			100, "IN_ERROR");
		return -EIO;
	}
	bootstrap_status_update(
		"cluster_config: cluster metadata persisted",
		80, "OP_PENDING");
	return 0;
}

int guard_sock_handle_cluster_init(const struct hive_guard_sock_join_sec *req)
{
    if(hifs_sql_runtime_blocked()) { errno=EOPNOTSUPP; return -EOPNOTSUPP; }
	struct hive_storage_node local;
	char raft_log_path[sizeof(HIVE_GUARD_RAFT_DIR) + 16];
	int log_fd;

	if (!req)
		return -EINVAL;
	uint16_t min_nodes = (uint16_t)(req->min_nodes_req
						? req->min_nodes_req : 1);

	int rc = guard_sock_ensure_directory(HIVE_DATA_DIR);

	if (rc != 0)
		return rc;
	rc = guard_sock_ensure_directory(HIVE_GUARD_RAFT_DIR);
	if (rc != 0)
		return rc;

	int n = snprintf(raft_log_path, sizeof(raft_log_path),
			 "%s/raft.log", HIVE_GUARD_RAFT_DIR);

	if (n < 0 || (size_t)n >= sizeof(raft_log_path))
		return -ENAMETOOLONG;
	log_fd = open(raft_log_path, O_CREAT | O_WRONLY | O_CLOEXEC, 0640);
	if (log_fd < 0) {
		fprintf(stderr,
			"hive_guard_sock: failed to open %s: %s\n",
			raft_log_path, strerror(errno));
		return -errno;
	}
	close(log_fd);

	if (!hifs_get_local_node_identity(&local))
		return -EIO;
	if (!local.guard_port)
		local.guard_port = hifs_local_guard_port();
	if (!local.stripe_port)
		local.stripe_port = local.guard_port;
	local.last_heartbeat = (uint64_t)time(NULL);

	hbc.cluster_id = req->cluster_id;
	hbc.storage_node_id = req->node_id ? (uint32_t)req->node_id : 1U;
	hbc.min_nodes_req = min_nodes;
	guard_sock_copy_field(hbc.cluster_state, sizeof(hbc.cluster_state),
			      req->cluster_state, "configuring");
	guard_sock_copy_field(hbc.database_state, sizeof(hbc.database_state),
			      req->database_state, "configured");
	guard_sock_copy_field(hbc.kv_state, sizeof(hbc.kv_state),
			      req->kv_state, "configured");
	guard_sock_copy_field(hbc.cont1_state, sizeof(hbc.cont1_state),
			      req->cont1_state, "configured");
	guard_sock_copy_field(hbc.cont2_state, sizeof(hbc.cont2_state),
			      req->cont2_state, "configured");
	guard_sock_copy_field(hbc.bootstrap_token, sizeof(hbc.bootstrap_token),
			      req->bootstrap_token, "");
	guard_sock_copy_field(hbc.first_boot_ts, sizeof(hbc.first_boot_ts),
			      req->first_boot_ts, "");
	guard_sock_copy_field(hbc.storage_node_name,
			      sizeof(hbc.storage_node_name),
			      local.name, "");
	guard_sock_copy_field(hbc.storage_node_address,
			      sizeof(hbc.storage_node_address),
			      local.address, "");
	guard_sock_copy_field(hbc.storage_node_uid,
			      sizeof(hbc.storage_node_uid),
			      local.uid, "");
	guard_sock_copy_field(hbc.storage_node_cduid,
			      sizeof(hbc.storage_node_cduid),
			      req->cduid, "");
	guard_sock_copy_field(hbc.storage_node_serial,
			      sizeof(hbc.storage_node_serial),
			      local.serial, "");
	hbc.storage_node_guard_port = local.guard_port;
	hbc.storage_node_stripe_port = local.stripe_port;
	hbc.storage_node_last_heartbeat = local.last_heartbeat;
	hbc.storage_node_fenced = 1;

	g_status_percent = guard_sock_progress_percent(req->config_progress);
	guard_sock_copy_field(g_config_state, sizeof(g_config_state),
			      req->config_status, "IDLE");
	guard_sock_copy_field(g_status_message, sizeof(g_status_message),
			      req->config_msg, "");

	enum bootstrap_request_type prev = g_pending_request_type;

	g_pending_request_type = BOOTSTRAP_REQ_CLUSTER;
	rc = update_node_for_add(&local);
	g_pending_request_type = prev;
	if (rc != 0)
		return rc;
    
    // Add RAFT INIT step here if needed in future
    // Add any other raft related initialization here
    bootstrap_status_update("RAFT_INIT", 95, "RAFT initialization complete, persisting record in DB.");

	const char *cluster_name = req->cluster_name[0]
		? req->cluster_name : NULL;
	const char *cluster_desc = req->cluster_desc[0]
		? req->cluster_desc : NULL;

	if (!hifs_persist_cluster_record(req->cluster_id,
					 cluster_name, cluster_desc,
					 min_nodes))
		return -EIO;

	fprintf(stdout,
		"hive_guard_sock: cluster_init complete cluster=%llu node=%u\n",
		(unsigned long long)hbc.cluster_id,
		hbc.storage_node_id);
	fflush(stdout);

    bootstrap_status_update("RAFT_INIT", 100, "Cluster initialization complete.");
	return 0;
}

static int guard_sock_handle_join_sec(const struct hive_guard_sock_join_sec *req)
{
	struct hive_guard_join_context ctx = {
		.cluster_id = req->cluster_id,
		.node_id = req->node_id,
		.machine_uid = NULL,
		.cduid = req->cduid[0] ? req->cduid : NULL,
		.cluster_name = req->cluster_name[0] ? req->cluster_name : NULL,
		.cluster_desc = req->cluster_desc[0] ? req->cluster_desc : NULL,
		.cluster_state = req->cluster_state[0]
			? req->cluster_state : NULL,
		.database_state = req->database_state[0]
			? req->database_state : NULL,
		.kv_state = req->kv_state[0] ? req->kv_state : NULL,
		.cont1_state = req->cont1_state[0] ? req->cont1_state : NULL,
		.cont2_state = req->cont2_state[0] ? req->cont2_state : NULL,
		.min_nodes_required = req->min_nodes_req,
		.flags = 0,
		.first_boot_ts = req->first_boot_ts[0]
			? req->first_boot_ts : NULL,
		.config_status = req->config_status[0]
			? req->config_status : NULL,
		.config_progress = req->config_progress[0]
			? req->config_progress : NULL,
		.config_message = req->config_msg[0]
			? req->config_msg : NULL,
		.hive_version = req->hive_version[0]
			? req->hive_version : NULL,
		.hive_patch_level = req->hive_patch_level[0]
			? req->hive_patch_level : NULL,
		.user_id = req->user_id[0] ? req->user_id : NULL,
		.job_id = req->job_id[0] ? req->job_id : NULL,
	};
	if (req->action[0] && strcmp(req->action, "node_join") == 0)
		return guard_sock_handle_node_join(req);
    if (req->action[0] && strcmp(req->action, "cluster_init") == 0)
		return guard_sock_handle_cluster_init(req);
	fprintf(stdout,
		"hive_guard_sock: join_sec cluster=%llu node=%llu "
		"state=%s progress=%s\n",
		(unsigned long long)ctx.cluster_id,
		(unsigned long long)ctx.node_id,
		ctx.cluster_state ? ctx.cluster_state : "unknown",
		ctx.config_progress ? ctx.config_progress : "n/a");
	fflush(stdout);
	(void)ctx;
	return 0;
}

int hive_guard_apply_join_sec(const struct hive_guard_sock_join_sec *req)
{
    if(hifs_sql_runtime_blocked()) { errno=EOPNOTSUPP; return -EOPNOTSUPP; }
	if (!req)
		return -EINVAL;
	return guard_sock_handle_join_sec(req);
}

static void guard_sock_send_status_response(int fd)
{
	char msg_buf[128];
	char state_buf[32];
	char progress_buf[16];
	char resp[256];

	json_escape_string(g_status_message, msg_buf, sizeof(msg_buf));
	json_escape_string(g_config_state, state_buf, sizeof(state_buf));
	snprintf(progress_buf, sizeof(progress_buf), "%u%%",
		 g_status_percent);
	snprintf(resp, sizeof(resp),
		 "{\"ok\":true,"
		 "\"config_status\":\"%s\","
		 "\"config_progress\":\"%s\","
		 "\"config_msg\":\"%s\"}",
		 state_buf[0] ? state_buf : "IDLE",
		 progress_buf,
		 msg_buf[0] ? msg_buf : "IDLE");
	hive_common_sock_respond(fd, resp);
	hive_common_sock_respond(fd, "\n");
}

static void guard_sock_send_token_response(int fd, const char *token,
				      const struct hive_guard_token_metadata *meta)
{
	char token_buf[GUARD_SOCK_TOKEN_LEN * 6 + 3];
	char first_boot_buf[HIVE_GUARD_TOKEN_TS_LEN * 6 + 3];
	char tid_buf[HIVE_GUARD_UUID_STR_LEN * 6 + 3];
	char token_type_buf[HIVE_GUARD_TOKEN_TYPE_LEN * 6 + 3];
	char host_uuid_buf[HIVE_GUARD_UID_LEN * 6 + 3];
	char host_mid_buf[HIVE_GUARD_UID_LEN * 6 + 3];
	char issued_at_buf[HIVE_GUARD_TOKEN_TS_LEN * 6 + 3];
	char expires_at_buf[HIVE_GUARD_TOKEN_TS_LEN * 6 + 3];
	char approved_at_buf[HIVE_GUARD_TOKEN_TS_LEN * 6 + 3];
	char approved_by_buf[HIVE_USER_ID_LEN * 6 + 3];
	char resp[1024];
	const bool have_meta = meta != NULL;
	const char *bootstrap = json_escape_string(token, token_buf,
				       sizeof(token_buf));
	const char *first_boot = json_escape_string(
			have_meta ? meta->first_boot_ts : "",
			first_boot_buf, sizeof(first_boot_buf));
	const char *tid = json_escape_string(have_meta ? meta->tid : "",
					  tid_buf, sizeof(tid_buf));
	const char *token_type = json_escape_string(
			have_meta ? meta->token_type : "",
			token_type_buf, sizeof(token_type_buf));
	const char *host_uuid = json_escape_string(
			have_meta ? meta->host_uuid : "",
			host_uuid_buf, sizeof(host_uuid_buf));
	const char *host_mid = json_escape_string(
			have_meta ? meta->host_mid : "",
			host_mid_buf, sizeof(host_mid_buf));
	const char *issued_at = json_escape_string(
			have_meta ? meta->issued_at : "",
			issued_at_buf, sizeof(issued_at_buf));
	const char *expires_at = json_escape_string(
			have_meta ? meta->expires_at : "",
			expires_at_buf, sizeof(expires_at_buf));
	const char *approved_at = json_escape_string(
			have_meta ? meta->approved_at : "",
			approved_at_buf, sizeof(approved_at_buf));
	const char *approved_by = json_escape_string(
			have_meta ? meta->approved_by : "",
			approved_by_buf, sizeof(approved_by_buf));
	uint64_t cluster_id = have_meta && meta->has_cluster_id ?
		meta->cluster_id : 0;
	const char *cluster_id_flag =
		have_meta && meta->has_cluster_id ? "true" : "false";
	int written = snprintf(resp, sizeof(resp),
			       "{\"command\":\"newtoken\"," \
			       "\"bootstrap_token\":\"%s\"," \
			       "\"cluster_id\":%llu," \
			       "\"has_cluster_id\":%s," \
			       "\"first_boot_ts\":\"%s\"," \
			       "\"tid\":\"%s\"," \
			       "\"token_type\":\"%s\"," \
			       "\"host_uuid\":\"%s\"," \
			       "\"host_mid\":\"%s\"," \
			       "\"issued_at\":\"%s\"," \
			       "\"expires_at\":\"%s\"," \
			       "\"approved_at\":\"%s\"," \
			       "\"approved_by\":\"%s\"}\n",
			       bootstrap,
			       (unsigned long long)cluster_id,
			       cluster_id_flag,
			       first_boot,
			       tid,
			       token_type,
			       host_uuid,
			       host_mid,
			       issued_at,
			       expires_at,
			       approved_at,
			       approved_by);
	if (written < 0 || (size_t)written >= sizeof(resp)) {
		hive_common_sock_respond(fd,
				       "ERR token response too large\n");
		return;
	}
	hive_common_sock_respond(fd, resp);
}

static bool guard_sock_try_handle_token_request(int fd, const char *json)
{
	struct guard_sock_token_request token_req;
	struct hive_guard_token_metadata meta;
	char command[32];
	uint64_t len_val = GUARD_SOCK_TOKEN_LEN;
	bool has_len;
	char token[GUARD_SOCK_TOKEN_LEN + 1];
	size_t token_len = GUARD_SOCK_TOKEN_LEN;

	memset(&token_req, 0, sizeof(token_req));
	if (!guard_sock_parse_string_value(json, "command",
					   command, sizeof(command)))
		return false;
	if (strcmp(command, "newtoken") != 0 &&
	    strcmp(command, "node_token") != 0 &&
	    strcmp(command, "generate_node_token") != 0)
		return false;
	token_req.has_cluster_id =
		guard_sock_parse_u64_value(json, "cluster_id",
					   &token_req.cluster_id);
	if (!token_req.has_cluster_id &&
	    !guard_sock_value_is_null(json, "cluster_id")) {
		hive_common_sock_respond(
			fd,
			"ERR cluster_id missing or invalid\n");
		return true;
	}
	if (!guard_sock_parse_string_or_null(json, "bootstrap_token",
					     token_req.bootstrap_token,
					     sizeof(token_req.bootstrap_token),
					     NULL)) {
		hive_common_sock_respond(fd,
					 "ERR bootstrap_token missing\n");
		return true;
	}
	if (!guard_sock_parse_string_or_null(json, "first_boot_ts",
					     token_req.first_boot_ts,
					     sizeof(token_req.first_boot_ts),
					     NULL)) {
		hive_common_sock_respond(fd,
					 "ERR first_boot_ts missing\n");
		return true;
	}
	if (!guard_sock_parse_string_or_null(json, "tid",
					     token_req.tid,
					     sizeof(token_req.tid),
					     NULL)) {
		hive_common_sock_respond(fd,
					 "ERR tid missing\n");
		return true;
	}
	bool has_token_type = false;
	if (!guard_sock_parse_string_or_null(json, "t_type",
					     token_req.token_type,
					     sizeof(token_req.token_type),
					     &has_token_type) ||
	    !has_token_type || !token_req.token_type[0]) {
		hive_common_sock_respond(fd,
					 "ERR t_type must be provided\n");
		return true;
	}
	bool has_host_mid = false;
	if (!guard_sock_parse_string_or_null(json, "host_mid",
					     token_req.host_mid,
					     sizeof(token_req.host_mid),
					     &has_host_mid) ||
	    !has_host_mid || !token_req.host_mid[0]) {
		hive_common_sock_respond(fd,
					 "ERR host_mid must be provided\n");
		return true;
	}
	if (!guard_sock_parse_string_or_null(json, "issued_at",
					     token_req.issued_at,
					     sizeof(token_req.issued_at),
					     NULL)) {
		hive_common_sock_respond(fd,
					 "ERR issued_at missing\n");
		return true;
	}
	if (!guard_sock_parse_string_or_null(json, "expires_at",
					     token_req.expires_at,
					     sizeof(token_req.expires_at),
					     NULL)) {
		hive_common_sock_respond(fd,
					 "ERR expires_at missing\n");
		return true;
	}
	if (!guard_sock_parse_string_or_null(json, "approved_at",
					     token_req.approved_at,
					     sizeof(token_req.approved_at),
					     NULL)) {
		hive_common_sock_respond(fd,
					 "ERR approved_at missing\n");
		return true;
	}
	if (!guard_sock_parse_string_or_null(json, "approved_by",
					     token_req.approved_by,
					     sizeof(token_req.approved_by),
					     NULL)) {
		hive_common_sock_respond(fd,
					 "ERR approved_by missing\n");
		return true;
	}
	memset(&meta, 0, sizeof(meta));
	meta.cluster_id = token_req.cluster_id;
	meta.has_cluster_id = token_req.has_cluster_id;
	guard_sock_copy_field(meta.bootstrap_token, sizeof(meta.bootstrap_token),
			      token_req.bootstrap_token, "");
	guard_sock_copy_field(meta.first_boot_ts, sizeof(meta.first_boot_ts),
			      token_req.first_boot_ts, "");
	guard_sock_copy_field(meta.token_type, sizeof(meta.token_type),
			      token_req.token_type, "");
	guard_sock_copy_field(meta.host_mid, sizeof(meta.host_mid),
			      token_req.host_mid, "");
	guard_sock_copy_field(meta.issued_at, sizeof(meta.issued_at),
			      token_req.issued_at, "");
	guard_sock_copy_field(meta.expires_at, sizeof(meta.expires_at),
			      token_req.expires_at, "");
	guard_sock_copy_field(meta.approved_at, sizeof(meta.approved_at),
			      token_req.approved_at, "");
	guard_sock_copy_field(meta.approved_by, sizeof(meta.approved_by),
			      token_req.approved_by, "");
	has_len = guard_sock_parse_u64_value(json, "token_len", &len_val);
	if (has_len) {
		token_len = (size_t)len_val;
		if (token_len != GUARD_SOCK_TOKEN_LEN) {
			hive_common_sock_respond(
				fd,
				"ERR token_len must be 43 characters\n");
			return true;
		}
	}
	if (hive_guard_generate_node_token(token, &meta) != 0) {
		hive_common_sock_respond(fd,
				"ERR token generation failed\n");
		return true;
	}
	guard_sock_send_token_response(fd, token, &meta);
	return true;
}

static bool guard_sock_try_handle_setting_request(int fd, const char *json)
{
	char command[32];
	char setting_name[HG_CLUSTER_SETTING_KEY_MAX];
	char setting_value[HG_CLUSTER_SETTING_VALUE_MAX];

	if (!guard_sock_parse_string_value(json, "command",
					   command, sizeof(command)))
		return false;
	if (strcmp(command, "update_setting") != 0)
		return false;

	if (!guard_sock_parse_string_value(json, "setting_name",
					   setting_name,
					   sizeof(setting_name))) {
		hive_common_sock_respond(fd, "ERR setting_name missing\n");
		return true;
	}
	if (!hg_guard_setting_key_is_valid(setting_name)) {
		hive_common_sock_respond(fd, "ERR invalid setting_name\n");
		return true;
	}

	bool has_value = false;
	if (!guard_sock_parse_string_or_null(json,
					     "setting_value",
					     setting_value,
					     sizeof(setting_value),
					     &has_value) ||
	    !has_value) {
		hive_common_sock_respond(fd, "ERR setting_value missing\n");
		return true;
	}
	if (!hg_guard_setting_value_is_valid(setting_value)) {
		hive_common_sock_respond(fd, "ERR invalid setting_value\n");
		return true;
	}

	int bcast_rc = hg_sn_broadcast_setting_update(setting_name,
						      setting_value);
	if (bcast_rc != 0) {
		hive_common_sock_respond(fd,
					 "ERR unable to forward setting\n");
		return true;
	}

	int rc = hive_guard_apply_setting_update(setting_name,
						 setting_value,
						 true);
	if (rc != 0) {
		hive_common_sock_respond(fd, "ERR setting apply failed\n");
		return true;
	}

	hive_common_sock_respond(fd, "OK\n");
	return true;
}

static bool guard_sock_dispatch_request(int fd, const char *json)
{
	struct hive_guard_sock_join_sec join_req;
	struct hive_guard_sock_cluster_join cluster_req;

	if (guard_sock_try_handle_setting_request(fd, json))
		return true;
	if (guard_sock_parse_join_request(json, &join_req)) {
		if (guard_sock_handle_join_sec(&join_req) == 0) {
			hive_common_sock_respond(fd, "OK\n");
			return true;
		}
		hive_common_sock_respond(fd, "ERR node join failed\n");
		return false;
	}
	if (guard_sock_parse_cluster_join(json, &cluster_req)) {
		if (guard_sock_handle_cluster_join(&cluster_req) == 0) {
			hive_common_sock_respond(fd, "OK\n");
			return true;
		}
		hive_common_sock_respond(fd, "ERR cluster join failed\n");
		return false;
	}
	if (guard_sock_try_handle_token_request(fd, json))
		return true;
	if (guard_sock_try_handle_status_request(fd, json))
		return true;
	hive_common_sock_respond(fd, "ERR unknown command\n");
	return false;
}

static void guard_sock_process_client(int fd)
{
	char buf[HIVE_GUARD_SOCK_MSG_MAX];

	if (!hive_common_sock_read_json_request(fd, buf, sizeof(buf))) {
		hive_common_sock_respond(fd, "ERR invalid payload\n");
		return;
	}

	(void)guard_sock_dispatch_request(fd, buf);
}

static void guard_sock_make_nonblocking(int fd)
{
	int flags = fcntl(fd, F_GETFL, 0);

	if (flags >= 0)
		fcntl(fd, F_SETFL, flags | O_NONBLOCK);
}

static void *hive_guard_sock_thread_main(void *arg)
{
	(void)arg;
	struct hive_common_sock_params params = {
		.default_path = HIVE_GUARD_SOCK_PATH,
		.path = NULL,
		.backlog = HIVE_GUARD_SOCK_BACKLOG,
		.mode = 0660,
		.resolved_path = g_guard_sock_path,
		.resolved_path_len = sizeof(g_guard_sock_path),
	};
	int listener = hive_common_sock_create_listener(&params);
	if (listener < 0) {
		fprintf(stderr,
			"hive_guard_sock: failed to create listener: %s\n",
			strerror(errno));
		return NULL;
	}

	g_guard_sock_listener = listener;
	guard_sock_make_nonblocking(listener);

	struct pollfd pfd = {
		.fd = listener,
		.events = POLLIN,
	};

	while (!g_guard_sock_stop) {
		pfd.revents = 0;
		int rc = poll(&pfd, 1, 250);

		if (rc < 0) {
			if (errno == EINTR)
				continue;
			fprintf(stderr,
				"hive_guard_sock: poll failed: %s\n",
				strerror(errno));
			break;
		}
		if (rc == 0)
			continue;
		if (pfd.revents & POLLIN) {
			for (;;) {
				int client = accept(listener, NULL, NULL);
				if (client < 0) {
					if (errno == EINTR)
						continue;
					if (errno == EAGAIN ||
					    errno == EWOULDBLOCK)
						break;
					fprintf(stderr,
						"hive_guard_sock: accept failed: %s\n",
						strerror(errno));
					g_guard_sock_stop = 1;
					break;
				}
				guard_sock_process_client(client);
				close(client);
			}
		}
		if (pfd.revents & (POLLERR | POLLHUP | POLLNVAL))
			break;
	}

	hive_common_sock_destroy_listener(listener, g_guard_sock_path);
	g_guard_sock_listener = -1;
	return NULL;
}

int hive_guard_sock_start(void)
{
    if(hifs_sql_runtime_blocked()) { errno=EOPNOTSUPP; return -EOPNOTSUPP; }
	if (g_guard_sock_thread_running)
		return 0;

	g_guard_sock_stop = 0;
	int rc = pthread_create(&g_guard_sock_thread,
				NULL,
				hive_guard_sock_thread_main,
				NULL);
	if (rc != 0) {
		errno = rc;
		return -1;
	}
	g_guard_sock_thread_running = true;
	return 0;
}

void hive_guard_sock_stop(void)
{
	if (!g_guard_sock_thread_running)
		return;

	g_guard_sock_stop = 1;
	pthread_join(g_guard_sock_thread, NULL);
	g_guard_sock_thread_running = false;
}
