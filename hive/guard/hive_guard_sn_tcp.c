/**
 * HiveFS
 *
 * Hive Mind Filesystem
 * By K. B. Trotman
 * License: GNU GPL as of 2023
 *
 */

/**
 * Lightweight TCP helper for sending/receiving EC stripes between nodes.
 * This is evolving intoa fully-fledged inter-cluster communication as 
 * data transfers, encryption, and security is slowly added.
 */

#include "../common/hive_common_sql_policy.h"
#include "hive_guard_sn_tcp.h"
#include "hive_guard_kv.h"
#include "hive_guard_sql.h"
#include "hive_guard_sock.h"
#include "hive_guard_raft.h"
#include "hive_guard_auth.h"
#include "hive_guard_stats.h"
#include "../common/hive_common.h"

#include <arpa/inet.h>
#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <poll.h>
#include <netdb.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/sendfile.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/types.h>
#include <unistd.h>

#define OPENSSL_SUPPRESS_DEPRECATED
#include <openssl/sha.h>

#define HIFS_STRIPE_TCP_BACKLOG      8

struct stripe_msg_header {
	uint32_t storage_node_id;
	uint32_t shard_id;
	uint64_t estripe_id;
	uint32_t payload_len;
} __attribute__((packed));

#define HG_TOKEN_METADATA_MAGIC 0x48544D44u
#define HG_TOKEN_METADATA_VERSION 1
#define HG_TOKEN_METADATA_CMD_STORE 1
#define HG_TOKEN_METADATA_TIMEOUT_MS 3000

#define HG_SETTING_MSG_MAGIC 0x48535455u
#define HG_SETTING_MSG_VERSION 1
#define HG_SETTING_MSG_CMD_UPDATE 1
#define HG_SETTING_TIMEOUT_MS 3000
#define HG_SETTING_RETRY_MIN_SECONDS 90
#define HG_SETTING_RETRY_JITTER_SECONDS 30
#define HG_SETTING_RETRY_MAX_ENTRIES 64

#define HG_STATS_MSG_MAGIC 0x48535453u
#define HG_STATS_MSG_VERSION 1
#define HG_STATS_MSG_CMD_PUSH 1

struct hg_token_metadata_header {
	uint32_t magic;
	uint16_t version;
	uint16_t command;
	uint32_t payload_len;
} __attribute__((packed));

struct hg_token_metadata_payload {
	uint64_t cluster_id_be;
	uint8_t has_cluster_id;
	uint8_t reserved[7];
	char bootstrap_token[HIVE_GUARD_BOOTSTRAP_TOKEN_LEN];
	char first_boot_ts[HIVE_GUARD_TOKEN_TS_LEN];
	char tid[HIVE_GUARD_UUID_STR_LEN];
	char token_type[HIVE_GUARD_TOKEN_TYPE_LEN];
	char host_uuid[HIVE_GUARD_UID_LEN];
	char host_mid[HIVE_GUARD_UID_LEN];
	char issued_at[HIVE_GUARD_TOKEN_TS_LEN];
	char expires_at[HIVE_GUARD_TOKEN_TS_LEN];
	char approved_at[HIVE_GUARD_TOKEN_TS_LEN];
	char approved_by[HIVE_USER_ID_LEN];
} __attribute__((packed));

struct hg_token_metadata_response {
	uint32_t magic;
	int32_t status;
} __attribute__((packed));

struct hg_setting_msg_header {
	uint32_t magic;
	uint16_t version;
	uint16_t command;
	uint32_t payload_len;
} __attribute__((packed));

struct hg_setting_msg_payload {
	char key[HG_CLUSTER_SETTING_KEY_MAX];
	char value[HG_CLUSTER_SETTING_VALUE_MAX];
} __attribute__((packed));

struct hg_setting_msg_response {
	uint32_t magic;
	int32_t status;
} __attribute__((packed));

struct hg_stats_msg_header {
	uint32_t magic;
	uint16_t version;
	uint16_t command;
	uint32_t payload_len;
} __attribute__((packed));

struct hg_stats_wire_record {
	uint32_t node_id_be;
	uint64_t ts_be;
	uint64_t load_avg_x100_be;
	uint64_t kv_putblock_calls_be;
	uint64_t kv_putblock_bytes_be;
	uint64_t dedup_hits_be;
	uint64_t dedup_misses_be;
	uint64_t rocksdb_writes_be;
	uint64_t rocksdb_write_ns_be;
	uint64_t contig_calls_be;
	uint64_t contig_bytes_be;
	uint64_t tcp_rx_bytes_be;
	uint64_t tcp_tx_bytes_be;

	uint32_t cpu_be;
	uint32_t mem_used_be;
	uint32_t mem_avail_be;
	uint32_t read_iops_be;
	uint32_t write_iops_be;
	uint32_t total_iops_be;
	uint32_t meta_chan_ps_be;
	uint32_t incoming_mbps_be;
	uint32_t cl_outgoing_mbps_be;
	uint32_t sn_in_mbps_be;
	uint32_t sn_out_mbps_be;
	uint32_t writes_mbps_be;
	uint32_t reads_mbps_be;
	uint32_t throughput_be;
	uint32_t c_net_in_be;
	uint32_t c_net_out_be;
	uint32_t s_net_in_be;
	uint32_t s_net_out_be;
	uint32_t avg_wr_latency_be;
	uint32_t avg_rd_latency_be;
	uint32_t sees_warning_be;
	uint32_t sees_error_be;
	uint32_t cont1_isok_be;
	uint32_t cont2_isok_be;
	uint32_t clients_be;

	uint8_t has_message;
	uint8_t has_cont1_message;
	uint8_t has_cont2_message;
	uint8_t reserved;
	char message[HG_STATS_MESSAGE_MAX];
	char cont1_message[HG_STATS_MESSAGE_MAX];
	char cont2_message[HG_STATS_MESSAGE_MAX];
} __attribute__((packed));

struct hg_setting_retry_entry {
	uint32_t node_id;
	char key[HG_CLUSTER_SETTING_KEY_MAX];
	char value[HG_CLUSTER_SETTING_VALUE_MAX];
	uint64_t next_attempt_ns;
	unsigned attempts;
	bool active;
};

static pthread_t sn_thread;
static int sn_listen_fd = -1;
static _Atomic bool sn_running = false;
static uint16_t sn_port = HIFS_STRIPE_TCP_DEFAULT_PORT;
static hifs_sn_recv_cb sn_recv_cb;
static pthread_mutex_t sn_cancel_mutex = PTHREAD_MUTEX_INITIALIZER;
static int sn_cancel_fd = -1; /* duplicate owned solely for shutdown cancellation */
static bool sn_data_only;
static const char *sn_bind_address;
static int tcp_recv_file_on_new_node(int sock_fd);
extern const char *g_snapshot_dir;
extern const char *g_mysqldump_path;
extern const char *g_mysql_defaults_file;
extern const char *g_mysql_db_name;
static pthread_mutex_t g_setting_retry_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_setting_retry_cv = PTHREAD_COND_INITIALIZER;
static pthread_t g_setting_retry_thread;
static bool g_setting_retry_thread_started;
static struct hg_setting_retry_entry g_setting_retries[HG_SETTING_RETRY_MAX_ENTRIES];

static uint64_t htonll(uint64_t v)
{
#if __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
	return ((uint64_t)htonl(v & 0xFFFFFFFFULL) << 32) | htonl(v >> 32);
#else
	return v;
#endif
}

static uint64_t ntohll(uint64_t v)
{
	return htonll(v);
}

static void hg_setting_copy_field(char *dst, size_t dst_len, const char *src)
{
	if (!dst || dst_len == 0)
		return;
	if (!src)
		src = "";
	size_t len = strnlen(src, dst_len - 1);
	memcpy(dst, src, len);
	dst[len] = '\0';
}

static void hg_token_metadata_payload_from_meta(
	struct hg_token_metadata_payload *dst,
	const struct hive_guard_token_metadata *src)
{
	if (!dst) {
		return;
	}
	memset(dst, 0, sizeof(*dst));
	if (!src) {
		return;
	}
	dst->cluster_id_be = htonll(src->cluster_id);
	dst->has_cluster_id = src->has_cluster_id ? 1 : 0;
	memcpy(dst->bootstrap_token,
	       src->bootstrap_token,
	       sizeof(dst->bootstrap_token));
	memcpy(dst->first_boot_ts,
	       src->first_boot_ts,
	       sizeof(dst->first_boot_ts));
	memcpy(dst->tid, src->tid, sizeof(dst->tid));
	memcpy(dst->token_type, src->token_type, sizeof(dst->token_type));
	memcpy(dst->host_uuid, src->host_uuid, sizeof(dst->host_uuid));
	memcpy(dst->host_mid, src->host_mid, sizeof(dst->host_mid));
	memcpy(dst->issued_at, src->issued_at, sizeof(dst->issued_at));
	memcpy(dst->expires_at, src->expires_at, sizeof(dst->expires_at));
	memcpy(dst->approved_at, src->approved_at, sizeof(dst->approved_at));
	memcpy(dst->approved_by, src->approved_by, sizeof(dst->approved_by));
}

static void hg_token_metadata_payload_to_meta(
	struct hive_guard_token_metadata *dst,
	const struct hg_token_metadata_payload *src)
{
	if (!dst || !src) {
		return;
	}
	memset(dst, 0, sizeof(*dst));
	dst->cluster_id = ntohll(src->cluster_id_be);
	dst->has_cluster_id = src->has_cluster_id ? true : false;
	memcpy(dst->bootstrap_token,
	       src->bootstrap_token,
	       sizeof(dst->bootstrap_token));
	dst->bootstrap_token[sizeof(dst->bootstrap_token) - 1] = '\0';
	memcpy(dst->first_boot_ts,
	       src->first_boot_ts,
	       sizeof(dst->first_boot_ts));
	dst->first_boot_ts[sizeof(dst->first_boot_ts) - 1] = '\0';
	memcpy(dst->tid, src->tid, sizeof(dst->tid));
	dst->tid[sizeof(dst->tid) - 1] = '\0';
	memcpy(dst->token_type, src->token_type, sizeof(dst->token_type));
	dst->token_type[sizeof(dst->token_type) - 1] = '\0';
	memcpy(dst->host_uuid, src->host_uuid, sizeof(dst->host_uuid));
	dst->host_uuid[sizeof(dst->host_uuid) - 1] = '\0';
	memcpy(dst->host_mid, src->host_mid, sizeof(dst->host_mid));
	dst->host_mid[sizeof(dst->host_mid) - 1] = '\0';
	memcpy(dst->issued_at, src->issued_at, sizeof(dst->issued_at));
	dst->issued_at[sizeof(dst->issued_at) - 1] = '\0';
	memcpy(dst->expires_at, src->expires_at, sizeof(dst->expires_at));
	dst->expires_at[sizeof(dst->expires_at) - 1] = '\0';
	memcpy(dst->approved_at, src->approved_at, sizeof(dst->approved_at));
	dst->approved_at[sizeof(dst->approved_at) - 1] = '\0';
	memcpy(dst->approved_by, src->approved_by, sizeof(dst->approved_by));
	dst->approved_by[sizeof(dst->approved_by) - 1] = '\0';
}

static ssize_t write_full(int fd, const void *buf, size_t len)
{
	size_t total = 0;
	const uint8_t *in = buf;
	while (total < len) {
		ssize_t n = write(fd, in + total, len - total);
		if (n < 0) {
			if (errno == EINTR)
				continue;
			return -1;
		}
		total += (size_t)n;
	}
	return (ssize_t)total;
}

static ssize_t read_full(int fd, void *buf, size_t len)
{
	size_t total = 0;
	uint8_t *out = buf;
	while (total < len) {
		ssize_t n = read(fd, out + total, len - total);
		if (n == 0)
			return total; /* EOF */
		if (n < 0) {
			if (errno == EINTR)
				continue;
			return -1;
		}
		total += (size_t)n;
	}
	return (ssize_t)total;
}

static int hg_wait_for_fd(int fd, short events, int timeout_ms)
{
	struct pollfd pfd = {
		.fd = fd,
		.events = events,
	};
	for (;;) {
		int rc = poll(&pfd, 1, timeout_ms);
		if (rc < 0) {
			if (errno == EINTR)
				continue;
			int err = errno;
			return err ? -err : -EIO;
		}
		if (rc == 0)
			return -ETIMEDOUT;
		if (pfd.revents & (POLLERR | POLLHUP | POLLNVAL))
			return -EIO;
		return 0;
	}
}

#define SNAPSHOT_XFER_MAGIC 0x53584652u

struct snapshot_xfer_header {
	uint32_t magic;
	uint16_t version;
	uint16_t reserved;
	uint32_t source_len;
	uint32_t path_len;
	uint64_t file_size;
} __attribute__((packed));

#define HG_JOIN_CLUSTER_MAGIC 0x48474A4Eu
#define HG_JOIN_CLUSTER_FLAG_NEW_NODE    0x1u
#define HG_JOIN_CLUSTER_FLAG_LEARNER     0x2u
#define HG_JOIN_CLUSTER_TIMEOUT_MS       3000
#define HG_JOIN_CLUSTER_MAX_ATTEMPTS     3

struct hg_join_cluster_request_wire {
	uint32_t magic;
	uint16_t version;
	uint16_t reserved;
	uint32_t storage_node_id;
	uint32_t flags;
} __attribute__((packed));

struct hg_join_cluster_response_wire {
	uint32_t magic;
	int32_t status;
} __attribute__((packed));

static void handle_join_cluster_request(int fd);
static int hg_send_join_request_to_peer(const struct hive_storage_node *peer,
					unsigned int storage_node_id,
					uint32_t join_flags);
int hg_ask_to_join_cluster(unsigned int storage_node_id, uint32_t join_flags);
int hg_acept_request_to_join_cluster(unsigned int storage_node_id,
				     uint32_t join_flags);
static const struct hive_storage_node *
hg_find_storage_node(unsigned int storage_node_id);
static void handle_setting_update_request(int fd);
static void handle_stats_update_request(int fd);
static int hg_sn_send_setting_update_to_peer(const struct hive_storage_node *peer,
					     const char *key,
					     const char *value);
static int hg_sn_send_stats_to_peer(const struct hive_storage_node *peer,
				    const hg_stats_record_t *record);
static void hg_stats_record_to_wire(struct hg_stats_wire_record *dst,
				    const hg_stats_record_t *src);
static void hg_stats_record_from_wire(hg_stats_record_t *dst,
				      const struct hg_stats_wire_record *src);

static int parse_host_port_string(const char *addr,
				  char *host_out,
				  size_t host_len,
				  uint16_t *port_out)
{
	if (!addr || !host_out || host_len == 0 || !port_out)
		return -EINVAL;

	while (isspace((unsigned char)*addr))
		++addr;
	if (*addr == '\0')
		return -EINVAL;

	uint16_t port = HIFS_STRIPE_TCP_DEFAULT_PORT;
	size_t host_copy = 0;

	if (*addr == '[') {
		const char *end = strchr(addr, ']');
		if (!end || end == addr + 1)
			return -EINVAL;
		host_copy = (size_t)(end - addr - 1);
		if (host_copy >= host_len)
			host_copy = host_len - 1;
		memcpy(host_out, addr + 1, host_copy);
		host_out[host_copy] = '\0';
		if (end[1] == ':' && end[2]) {
			char *endptr = NULL;
			unsigned long val = strtoul(end + 2, &endptr, 10);
			if (!endptr || *endptr != '\0' || val == 0 || val > 0xFFFF)
				return -EINVAL;
			port = (uint16_t)val;
		}
	} else {
		const char *last_colon = strrchr(addr, ':');
		bool has_port = false;
		if (last_colon && last_colon[1]) {
			has_port = true;
			for (const char *p = last_colon + 1; *p; ++p) {
				if (!isdigit((unsigned char)*p)) {
					has_port = false;
					break;
				}
			}
		}
		if (has_port) {
			char *endptr = NULL;
			unsigned long val = strtoul(last_colon + 1, &endptr, 10);
			if (!endptr || *endptr != '\0' || val == 0 || val > 0xFFFF)
				return -EINVAL;
			port = (uint16_t)val;
			host_copy = (size_t)(last_colon - addr);
		} else {
			host_copy = strlen(addr);
		}
		if (host_copy == 0)
			return -EINVAL;
		if (host_copy >= host_len)
			host_copy = host_len - 1;
		memcpy(host_out, addr, host_copy);
		host_out[host_copy] = '\0';
	}

	*port_out = port;
	return 0;
}

static bool snapshot_rel_path_invalid(const char *path)
{
	if (!path || !*path)
		return true;

	for (const char *p = path; *p; ++p) {
		if (*p == '\0')
			break;
		if (p[0] == '.' && p[1] == '.') {
			bool at_seg_start = (p == path) || (p[-1] == '/');
			char next = p[2];
			bool at_seg_end = (next == '\0') || (next == '/');
			if (at_seg_start && at_seg_end)
				return true;
		}
	}
	return false;
}

struct snapshot_meta_record {
	char relative_path[PATH_MAX];
	char sha256[SHA256_DIGEST_LENGTH * 2 + 1];
	uint64_t snap_id;
	uint64_t raft_index;
};

static const char *snapshot_meta_filename(void)
{
	const char *slash = strrchr(HIVE_GUARD_SNAPSHOT_META_FILE, '/');
	return slash ? slash + 1 : HIVE_GUARD_SNAPSHOT_META_FILE;
}

static int snapshot_meta_path_from_base(const char *base_dir,
					char *out_path,
					size_t out_len)
{
	if (!out_path || out_len == 0)
		return -EINVAL;
	const char *dir = base_dir ? base_dir : "";
	size_t dir_len = strlen(dir);
	bool has_sep = dir_len > 0 && dir[dir_len - 1] == '/';
	int written = snprintf(out_path,
			       out_len,
			       "%s%s%s",
			       dir,
			       has_sep ? "" : "/",
			       snapshot_meta_filename());
	if (written < 0 || (size_t)written >= out_len)
		return -ENAMETOOLONG;
	return 0;
}

static void snapshot_digest_to_hex(const uint8_t *in, size_t len, char *out)
{
	static const char hex[] = "0123456789abcdef";
	for (size_t i = 0; i < len; ++i) {
		out[2 * i] = hex[(in[i] >> 4) & 0x0F];
		out[2 * i + 1] = hex[in[i] & 0x0F];
	}
	out[2 * len] = '\0';
}

static int snapshot_sha256_file_hex(const char *path, char *out_hex, size_t out_len)
{
	if (!path || !out_hex || out_len < (SHA256_DIGEST_LENGTH * 2 + 1))
		return -EINVAL;

	FILE *fp = fopen(path, "rb");
	if (!fp)
		return -errno;

	SHA256_CTX ctx;
	if (SHA256_Init(&ctx) != 1) {
		fclose(fp);
		return -EIO;
	}

	unsigned char buf[256 * 1024];
	size_t n = 0;
	while ((n = fread(buf, 1, sizeof(buf), fp)) > 0) {
		if (SHA256_Update(&ctx, buf, n) != 1) {
			fclose(fp);
			return -EIO;
		}
	}
	if (ferror(fp)) {
		int err = -errno;
		fclose(fp);
		return err;
	}
	fclose(fp);

	unsigned char digest[SHA256_DIGEST_LENGTH];
	if (SHA256_Final(digest, &ctx) != 1)
		return -EIO;
	snapshot_digest_to_hex(digest, SHA256_DIGEST_LENGTH, out_hex);
	return 0;
}

static int snapshot_meta_parse_string(const char *json,
				      const char *key,
				      char *out,
				      size_t out_len)
{
	if (!json || !key || !out || out_len == 0)
		return -EINVAL;

	char needle[64];
	int written = snprintf(needle, sizeof(needle), "\"%s\":\"", key);
	if (written < 0 || (size_t)written >= sizeof(needle))
		return -EINVAL;

	const char *start = strstr(json, needle);
	if (!start)
		return -EINVAL;
	start += written;
	const char *end = strchr(start, '"');
	if (!end)
		return -EINVAL;
	size_t len = (size_t)(end - start);
	if (len >= out_len)
		return -ENAMETOOLONG;
	memcpy(out, start, len);
	out[len] = '\0';
	return 0;
}

static int snapshot_meta_parse_u64(const char *json,
				   const char *key,
				   uint64_t *out_val)
{
	if (!json || !key || !out_val)
		return -EINVAL;

	char needle[64];
	int written = snprintf(needle, sizeof(needle), "\"%s\":", key);
	if (written < 0 || (size_t)written >= sizeof(needle))
		return -EINVAL;

	const char *start = strstr(json, needle);
	if (!start)
		return -EINVAL;
	start += written;

	errno = 0;
	char *endptr = NULL;
	unsigned long long val = strtoull(start, &endptr, 10);
	if (start == endptr || errno != 0)
		return -EINVAL;
	*out_val = (uint64_t)val;
	return 0;
}

static int snapshot_meta_load(const char *base_dir,
			      struct snapshot_meta_record *out)
{
	if (!out)
		return -EINVAL;

	char meta_path[PATH_MAX];
	int rc = snapshot_meta_path_from_base(base_dir, meta_path, sizeof(meta_path));
	if (rc != 0)
		return rc;

	FILE *fp = fopen(meta_path, "rb");
	if (!fp)
		return -errno;

	char buf[2048];
	size_t total = fread(buf, 1, sizeof(buf) - 1, fp);
	if (ferror(fp)) {
		rc = -errno;
		fclose(fp);
		return rc;
	}
	int c = fgetc(fp);
	if (c != EOF) {
		fclose(fp);
		return -EOVERFLOW;
	}
	buf[total] = '\0';
	fclose(fp);

	rc = snapshot_meta_parse_string(buf, "relative_path", out->relative_path, sizeof(out->relative_path));
	if (rc != 0)
		return rc;
	rc = snapshot_meta_parse_string(buf, "sha256", out->sha256, sizeof(out->sha256));
	if (rc != 0)
		return rc;
	if (strlen(out->sha256) != SHA256_DIGEST_LENGTH * 2)
		return -EINVAL;
	rc = snapshot_meta_parse_u64(buf, "snapshot_id", &out->snap_id);
	if (rc != 0)
		return rc;
	return snapshot_meta_parse_u64(buf, "raft_index", &out->raft_index);
}

static int snapshot_ids_from_path(const char *path,
				  uint64_t *snap_id,
				  uint64_t *snap_index)
{
	if (!path || !snap_id || !snap_index)
		return -EINVAL;

	unsigned long long sid = 0;
	unsigned long long sidx = 0;

	const char *file = strrchr(path, '/');
	file = file ? file + 1 : path;
	if (sscanf(file, "meta-snap-%llu-idx-%llu.sql", &sid, &sidx) == 2) {
		*snap_id = sid;
		*snap_index = sidx;
		return 0;
	}

	char *dup = strdup(path);
	if (!dup)
		return -ENOMEM;
	char *slash = strrchr(dup, '/');
	if (slash)
		*slash = '\0';
	const char *dir_name = NULL;
	if (slash) {
		char *parent = strrchr(dup, '/');
		dir_name = parent ? parent + 1 : dup;
	} else {
		dir_name = dup;
	}

	int rc = -EINVAL;
	if (dir_name &&
	    sscanf(dir_name, "snap-%llu-idx-%llu", &sid, &sidx) == 2) {
		*snap_id = sid;
		*snap_index = sidx;
		rc = 0;
	}
	free(dup);
	return rc;
}

static int stream_file_over_tcp(int sock_fd, int file_fd, off_t file_size)
{
	if (file_size <= 0)
		return 0;

#if defined(__linux__)
	off_t offset = 0;
	while (offset < file_size) {
		off_t remaining = file_size - offset;
		if (remaining <= 0)
			break;
		const off_t max_chunk = (off_t)(1UL << 30);
		size_t chunk = (size_t)((remaining > max_chunk) ? max_chunk : remaining);
		ssize_t sent = sendfile(sock_fd, file_fd, &offset, chunk);
		if (sent < 0) {
			if (errno == EINTR || errno == EAGAIN)
				continue;
			return -errno;
		}
		if (sent == 0)
			return -EIO;
	}
	return 0;
#else
	uint8_t buf[64 * 1024];
	while (1) {
		ssize_t r = read(file_fd, buf, sizeof(buf));
		if (r < 0) {
			if (errno == EINTR)
				continue;
			return -errno;
		}
		if (r == 0)
			break;
		ssize_t off = 0;
		while (off < r) {
			ssize_t w = write(sock_fd, buf + off, r - off);
			if (w < 0) {
				if (errno == EINTR)
					continue;
				return -errno;
			}
			off += w;
		}
	}
	return 0;
#endif
}

static int connect_to_host_port(const char *host, uint16_t port)
{
	if (!host || !*host)
		host = "127.0.0.1";
	if (!port)
		port = HIFS_STRIPE_TCP_DEFAULT_PORT;

	char port_str[16];
	snprintf(port_str, sizeof(port_str), "%u", port);

	struct addrinfo hints = {
		.ai_family = AF_UNSPEC,
		.ai_socktype = SOCK_STREAM,
	};
	struct addrinfo *res = NULL;
	int rc = getaddrinfo(host, port_str, &hints, &res);
	if (rc != 0) {
		fprintf(stderr, "stripe tcp: getaddrinfo(%s:%s) failed: %s\n",
		        host, port_str, gai_strerror(rc));
		return -1;
	}

	int fd = -1;
	for (struct addrinfo *ai = res; ai; ai = ai->ai_next) {
		fd = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
		if (fd < 0)
			continue;
		if (connect(fd, ai->ai_addr, ai->ai_addrlen) == 0)
			break;
		close(fd);
		fd = -1;
	}
	freeaddrinfo(res);
	return fd;
}

static void handle_fetch_request(int fd, const struct stripe_msg_header *req)
{
	if (fd < 0 || !req) {
		if (fd >= 0)
			close(fd);
		return;
	}

	uint8_t *chunk = NULL;
	size_t chunk_len = 0;
	if (hg_kv_get_estripe_chunk(req->estripe_id, &chunk, &chunk_len) != 0) {
		chunk = NULL;
		chunk_len = 0;
	}

	struct stripe_msg_header resp = {
		.storage_node_id = htonl(req->storage_node_id),
		.shard_id = htonl(req->shard_id),
		.estripe_id = htonll(req->estripe_id),
		.payload_len = htonl((uint32_t)chunk_len),
	};

	if (write_full(fd, &resp, sizeof(resp)) != (ssize_t)sizeof(resp)) {
		free(chunk);
		close(fd);
		return;
	}

	if (chunk_len > 0) {
		if (write_full(fd, chunk, chunk_len) != (ssize_t)chunk_len) {
			free(chunk);
			close(fd);
			return;
		}
	}

	free(chunk);
	close(fd);
}

static int hg_handle_token_metadata_locally(
	uint16_t command,
	const struct hive_guard_token_metadata *meta)
{
	if (!meta)
		return -EINVAL;
	if (command != HG_TOKEN_METADATA_CMD_STORE)
		return -ENOTSUP;
	return hg_raft_call_update_token(meta);
}

static int hg_submit_token_metadata_request(
	uint16_t command,
	const struct hive_guard_token_metadata *meta)
{
	if (!meta)
		return -EINVAL;
	if (command != HG_TOKEN_METADATA_CMD_STORE)
		return -ENOTSUP;
	if (!hg_guard_local_can_write())
		return -EAGAIN;
	return hg_handle_token_metadata_locally(command, meta);
}

static int hg_validate_join_request(unsigned int node_id)
{
	if (node_id == 0)
		return -EINVAL;
	return 0;
}

static int hg_submit_join_request(unsigned int node_id, uint32_t join_flags)
{
	int rc = hg_validate_join_request(node_id);
	if (rc != 0)
		return rc;
	if (!hg_guard_local_can_write())
		return -EAGAIN;
	return hg_acept_request_to_join_cluster(node_id, join_flags);
}

static void handle_token_metadata_request(int fd)
{
	if (fd < 0)
		return;

	struct hg_token_metadata_header hdr;
	struct hg_token_metadata_response resp = {
		.magic = htonl(HG_TOKEN_METADATA_MAGIC),
		.status = htonl(-EPROTO),
	};

	if (read_full(fd, &hdr, sizeof(hdr)) != (ssize_t)sizeof(hdr)) {
		close(fd);
		return;
	}

	uint32_t magic = ntohl(hdr.magic);
	uint16_t version = ntohs(hdr.version);
	uint32_t payload_len = ntohl(hdr.payload_len);
	uint16_t command = ntohs(hdr.command);

	if (magic != HG_TOKEN_METADATA_MAGIC ||
	    version != HG_TOKEN_METADATA_VERSION ||
	    payload_len != sizeof(struct hg_token_metadata_payload)) {
		write_full(fd, &resp, sizeof(resp));
		close(fd);
		return;
	}

	struct hg_token_metadata_payload payload;
	if (read_full(fd, &payload, sizeof(payload)) !=
	    (ssize_t)sizeof(payload)) {
		close(fd);
		return;
	}

	struct hive_guard_token_metadata meta;
	hg_token_metadata_payload_to_meta(&meta, &payload);

	int rc = hg_submit_token_metadata_request(command, &meta);

	resp.status = htonl((uint32_t)rc);
	write_full(fd, &resp, sizeof(resp));
	close(fd);
}

static void handle_setting_update_request(int fd)
{
	if (fd < 0)
		return;

	struct hg_setting_msg_header hdr;
	struct hg_setting_msg_response resp = {
		.magic = htonl(HG_SETTING_MSG_MAGIC),
		.status = htonl(-EPROTO),
	};

	if (read_full(fd, &hdr, sizeof(hdr)) != (ssize_t)sizeof(hdr)) {
		close(fd);
		return;
	}

	uint32_t magic = ntohl(hdr.magic);
	uint16_t version = ntohs(hdr.version);
	uint32_t payload_len = ntohl(hdr.payload_len);
	uint16_t command = ntohs(hdr.command);

	if (magic != HG_SETTING_MSG_MAGIC ||
	    version != HG_SETTING_MSG_VERSION ||
	    payload_len != sizeof(struct hg_setting_msg_payload) ||
	    command != HG_SETTING_MSG_CMD_UPDATE) {
		write_full(fd, &resp, sizeof(resp));
		close(fd);
		return;
	}

	struct hg_setting_msg_payload payload;
	if (read_full(fd, &payload, sizeof(payload)) !=
	    (ssize_t)sizeof(payload)) {
		close(fd);
		return;
	}
	payload.key[sizeof(payload.key) - 1] = '\0';
	payload.value[sizeof(payload.value) - 1] = '\0';

	int rc = hive_guard_apply_setting_update(payload.key,
						 payload.value,
						 false);
	resp.status = htonl((uint32_t)rc);
	write_full(fd, &resp, sizeof(resp));
	close(fd);
}

static void handle_stats_update_request(int fd)
{
	if (fd < 0)
		return;

	struct hg_stats_msg_header hdr;
	if (read_full(fd, &hdr, sizeof(hdr)) != (ssize_t)sizeof(hdr)) {
		close(fd);
		return;
	}

	uint32_t magic = ntohl(hdr.magic);
	uint16_t version = ntohs(hdr.version);
	uint16_t command = ntohs(hdr.command);
	uint32_t payload_len = ntohl(hdr.payload_len);

	if (magic != HG_STATS_MSG_MAGIC ||
	    version != HG_STATS_MSG_VERSION ||
	    command != HG_STATS_MSG_CMD_PUSH ||
	    payload_len != sizeof(struct hg_stats_wire_record)) {
		close(fd);
		return;
	}

	struct hg_stats_wire_record payload;
	if (read_full(fd, &payload, sizeof(payload)) !=
	    (ssize_t)sizeof(payload)) {
		close(fd);
		return;
	}
	close(fd);

	hg_stats_record_t record;
	hg_stats_record_from_wire(&record, &payload);
	(void)hifs_store_stats(&record);
}

static void hg_stats_record_to_wire(struct hg_stats_wire_record *dst,
				    const hg_stats_record_t *src)
{
	if (!dst)
		return;
	memset(dst, 0, sizeof(*dst));
	if (!src)
		return;

#define HG_STATS_WIRE_SET64(field) dst->field##_be = htonll(src->field)
#define HG_STATS_WIRE_SET32(field) dst->field##_be = htonl(src->field)
	HG_STATS_WIRE_SET32(node_id);
	HG_STATS_WIRE_SET64(ts);
	HG_STATS_WIRE_SET64(load_avg_x100);
	HG_STATS_WIRE_SET64(kv_putblock_calls);
	HG_STATS_WIRE_SET64(kv_putblock_bytes);
	HG_STATS_WIRE_SET64(dedup_hits);
	HG_STATS_WIRE_SET64(dedup_misses);
	HG_STATS_WIRE_SET64(rocksdb_writes);
	HG_STATS_WIRE_SET64(rocksdb_write_ns);
	HG_STATS_WIRE_SET64(contig_calls);
	HG_STATS_WIRE_SET64(contig_bytes);
	HG_STATS_WIRE_SET64(tcp_rx_bytes);
	HG_STATS_WIRE_SET64(tcp_tx_bytes);

	HG_STATS_WIRE_SET32(cpu);
	HG_STATS_WIRE_SET32(mem_used);
	HG_STATS_WIRE_SET32(mem_avail);
	HG_STATS_WIRE_SET32(read_iops);
	HG_STATS_WIRE_SET32(write_iops);
	HG_STATS_WIRE_SET32(total_iops);
	HG_STATS_WIRE_SET32(meta_chan_ps);
	HG_STATS_WIRE_SET32(incoming_mbps);
	HG_STATS_WIRE_SET32(cl_outgoing_mbps);
	HG_STATS_WIRE_SET32(sn_in_mbps);
	HG_STATS_WIRE_SET32(sn_out_mbps);
	HG_STATS_WIRE_SET32(writes_mbps);
	HG_STATS_WIRE_SET32(reads_mbps);
	HG_STATS_WIRE_SET32(throughput);
	HG_STATS_WIRE_SET32(c_net_in);
	HG_STATS_WIRE_SET32(c_net_out);
	HG_STATS_WIRE_SET32(s_net_in);
	HG_STATS_WIRE_SET32(s_net_out);
	HG_STATS_WIRE_SET32(avg_wr_latency);
	HG_STATS_WIRE_SET32(avg_rd_latency);
	HG_STATS_WIRE_SET32(sees_warning);
	HG_STATS_WIRE_SET32(sees_error);
	HG_STATS_WIRE_SET32(cont1_isok);
	HG_STATS_WIRE_SET32(cont2_isok);
	HG_STATS_WIRE_SET32(clients);
#undef HG_STATS_WIRE_SET64
#undef HG_STATS_WIRE_SET32

	dst->has_message = src->has_message;
	dst->has_cont1_message = src->has_cont1_message;
	dst->has_cont2_message = src->has_cont2_message;

	if (src->message[0]) {
		hifs_safe_strcpy(dst->message, sizeof(dst->message), src->message);
	}
	if (src->cont1_message[0]) {
		hifs_safe_strcpy(dst->cont1_message,
				 sizeof(dst->cont1_message),
				 src->cont1_message);
	}
	if (src->cont2_message[0]) {
		hifs_safe_strcpy(dst->cont2_message,
				 sizeof(dst->cont2_message),
				 src->cont2_message);
	}
}

static void hg_stats_record_from_wire(hg_stats_record_t *dst,
				      const struct hg_stats_wire_record *src)
{
	if (!dst)
		return;
	memset(dst, 0, sizeof(*dst));
	if (!src)
		return;

#define HG_STATS_WIRE_GET64(field) dst->field = ntohll(src->field##_be)
#define HG_STATS_WIRE_GET32(field) dst->field = ntohl(src->field##_be)
	HG_STATS_WIRE_GET32(node_id);
	HG_STATS_WIRE_GET64(ts);
	HG_STATS_WIRE_GET64(load_avg_x100);
	HG_STATS_WIRE_GET64(kv_putblock_calls);
	HG_STATS_WIRE_GET64(kv_putblock_bytes);
	HG_STATS_WIRE_GET64(dedup_hits);
	HG_STATS_WIRE_GET64(dedup_misses);
	HG_STATS_WIRE_GET64(rocksdb_writes);
	HG_STATS_WIRE_GET64(rocksdb_write_ns);
	HG_STATS_WIRE_GET64(contig_calls);
	HG_STATS_WIRE_GET64(contig_bytes);
	HG_STATS_WIRE_GET64(tcp_rx_bytes);
	HG_STATS_WIRE_GET64(tcp_tx_bytes);

	HG_STATS_WIRE_GET32(cpu);
	HG_STATS_WIRE_GET32(mem_used);
	HG_STATS_WIRE_GET32(mem_avail);
	HG_STATS_WIRE_GET32(read_iops);
	HG_STATS_WIRE_GET32(write_iops);
	HG_STATS_WIRE_GET32(total_iops);
	HG_STATS_WIRE_GET32(meta_chan_ps);
	HG_STATS_WIRE_GET32(incoming_mbps);
	HG_STATS_WIRE_GET32(cl_outgoing_mbps);
	HG_STATS_WIRE_GET32(sn_in_mbps);
	HG_STATS_WIRE_GET32(sn_out_mbps);
	HG_STATS_WIRE_GET32(writes_mbps);
	HG_STATS_WIRE_GET32(reads_mbps);
	HG_STATS_WIRE_GET32(throughput);
	HG_STATS_WIRE_GET32(c_net_in);
	HG_STATS_WIRE_GET32(c_net_out);
	HG_STATS_WIRE_GET32(s_net_in);
	HG_STATS_WIRE_GET32(s_net_out);
	HG_STATS_WIRE_GET32(avg_wr_latency);
	HG_STATS_WIRE_GET32(avg_rd_latency);
	HG_STATS_WIRE_GET32(sees_warning);
	HG_STATS_WIRE_GET32(sees_error);
	HG_STATS_WIRE_GET32(cont1_isok);
	HG_STATS_WIRE_GET32(cont2_isok);
	HG_STATS_WIRE_GET32(clients);
#undef HG_STATS_WIRE_GET64
#undef HG_STATS_WIRE_GET32

	dst->has_message = src->has_message;
	dst->has_cont1_message = src->has_cont1_message;
	dst->has_cont2_message = src->has_cont2_message;

	memcpy(dst->message, src->message, sizeof(dst->message));
	dst->message[sizeof(dst->message) - 1] = '\0';
	memcpy(dst->cont1_message, src->cont1_message,
	       sizeof(dst->cont1_message));
	dst->cont1_message[sizeof(dst->cont1_message) - 1] = '\0';
	memcpy(dst->cont2_message, src->cont2_message,
	       sizeof(dst->cont2_message));
	dst->cont2_message[sizeof(dst->cont2_message) - 1] = '\0';
}

static void handle_join_cluster_request(int fd)
{
	if (fd < 0) {
		return;
	}

	struct hg_join_cluster_request_wire req;
	struct hg_join_cluster_response_wire resp = {
		.magic = htonl(HG_JOIN_CLUSTER_MAGIC),
		.status = htonl(-EPROTO),
	};

	if (read_full(fd, &req, sizeof(req)) != (ssize_t)sizeof(req)) {
		close(fd);
		return;
	}

	if (ntohl(req.magic) != HG_JOIN_CLUSTER_MAGIC ||
	    ntohs(req.version) != 1 ||
	    ntohl(req.storage_node_id) == 0) {
		write_full(fd, &resp, sizeof(resp));
		close(fd);
		return;
	}

	unsigned int node_id = ntohl(req.storage_node_id);
	uint32_t join_flags = ntohl(req.flags);
	int rc = hg_submit_join_request(node_id, join_flags);

	resp.status = htonl(rc);
	write_full(fd, &resp, sizeof(resp));
	close(fd);
}

static void *sn_listener_thread(void *arg)
{
	(void)arg;
	while (sn_running) {
        pthread_mutex_lock(&sn_cancel_mutex);
        if (sn_cancel_fd >= 0) { close(sn_cancel_fd); sn_cancel_fd = -1; }
        pthread_mutex_unlock(&sn_cancel_mutex);
		struct sockaddr_storage ss;
		socklen_t slen = sizeof(ss);
		int fd = accept(sn_listen_fd, (struct sockaddr *)&ss, &slen);
		if (fd < 0) {
			if (errno == EINTR)
				continue;
            if (!sn_running) break;
			perror("stripe tcp: accept");
			continue;
		}

		pthread_mutex_lock(&sn_cancel_mutex);
        sn_cancel_fd = dup(fd);
        bool accepting = sn_running && sn_cancel_fd >= 0;
        pthread_mutex_unlock(&sn_cancel_mutex);
        if (!accepting) { close(fd); break; }
        struct timeval timeout = {.tv_sec = 2};
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
        setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout));
        uint32_t peek_magic = 0;
		ssize_t peeked;
		do {
			peeked = recv(fd, &peek_magic, sizeof(peek_magic),
				      MSG_PEEK | MSG_WAITALL);
		} while (peeked < 0 && errno == EINTR);

		if (peeked == (ssize_t)sizeof(peek_magic)) {
			uint32_t magic = ntohl(peek_magic);
            if (sn_data_only && (magic == SNAPSHOT_XFER_MAGIC || magic == HG_JOIN_CLUSTER_MAGIC ||
                magic == HG_TOKEN_METADATA_MAGIC || magic == HG_SETTING_MSG_MAGIC || magic == HG_STATS_MSG_MAGIC)) {
                close(fd); continue;
            }
			if (magic == SNAPSHOT_XFER_MAGIC) {
				tcp_recv_file_on_new_node(fd);
				continue;
			}
			if (magic == HG_JOIN_CLUSTER_MAGIC) {
				handle_join_cluster_request(fd);
				continue;
			}
			if (magic == HG_TOKEN_METADATA_MAGIC) {
				handle_token_metadata_request(fd);
				continue;
			}
			if (magic == HG_SETTING_MSG_MAGIC) {
				handle_setting_update_request(fd);
				continue;
			}
			if (magic == HG_STATS_MSG_MAGIC) {
				handle_stats_update_request(fd);
				continue;
			}
		}

		if (peeked != (ssize_t)sizeof(peek_magic)) {
			close(fd);
			continue;
		}

		struct stripe_msg_header hdr;
		if (read_full(fd, &hdr, sizeof(hdr)) != sizeof(hdr)) {
			close(fd);
			continue;
		}

		struct stripe_msg_header local = {
			.storage_node_id = ntohl(hdr.storage_node_id),
			.shard_id        = ntohl(hdr.shard_id),
			.estripe_id      = ntohll(hdr.estripe_id),
			.payload_len     = ntohl(hdr.payload_len),
		};

		if (sn_data_only && (local.storage_node_id != storage_node_id ||
            local.shard_id >= HIFS_EC_STRIPES || local.payload_len > 4u*1024u*1024u)) {
            close(fd); continue;
        }
        if (local.payload_len == 0) {
			handle_fetch_request(fd, &local);
			continue;
		}

		uint8_t *payload = NULL;
		if (local.payload_len) {
			payload = malloc(local.payload_len);
			if (!payload) {
				close(fd);
				continue;
			}
			if (read_full(fd, payload, local.payload_len) !=
			    (ssize_t)local.payload_len) {
				free(payload);
				close(fd);
				continue;
			}
		}
		close(fd);

		if (sn_recv_cb) {
			uint64_t dummy_offset = 0;
			sn_recv_cb(local.storage_node_id,
				   local.shard_id,
				   local.estripe_id,
				   payload,
				   local.payload_len,
				   &dummy_offset);
		}
		free(payload);
	}
	return NULL;
}

static int sn_start(uint16_t port, hifs_sn_recv_cb cb)
{
	if (sn_running)
		return 0;

	sn_recv_cb = cb;
	sn_port = port ? port : HIFS_STRIPE_TCP_DEFAULT_PORT;

	sn_listen_fd = socket(AF_INET, SOCK_STREAM, 0);
	if (sn_listen_fd < 0) {
		perror("stripe tcp: socket");
		return -1;
	}

	int opt = 1;
	setsockopt(sn_listen_fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

	struct sockaddr_in addr = {
		.sin_family = AF_INET,
		.sin_port = htons(sn_port),
		.sin_addr.s_addr = htonl(INADDR_ANY),
	};

	if (sn_bind_address && inet_pton(AF_INET, sn_bind_address, &addr.sin_addr) != 1) {
        close(sn_listen_fd); sn_listen_fd = -1; return -1;
    }
    if (bind(sn_listen_fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
		perror("stripe tcp: bind");
		close(sn_listen_fd);
		sn_listen_fd = -1;
		return -1;
	}

	if (listen(sn_listen_fd, HIFS_STRIPE_TCP_BACKLOG) < 0) {
		perror("stripe tcp: listen");
		close(sn_listen_fd);
		sn_listen_fd = -1;
		return -1;
	}

	sn_running = true;
	if (pthread_create(&sn_thread, NULL, sn_listener_thread, NULL) != 0) {
		perror("stripe tcp: pthread_create");
		close(sn_listen_fd);
		sn_listen_fd = -1;
		sn_running = false;
		return -1;
	}

	return 0;
}

int hifs_sn_tcp_start(uint16_t port, hifs_sn_recv_cb cb)
{
    if(hifs_sql_runtime_blocked()) { errno=EOPNOTSUPP; return -EOPNOTSUPP; } if (sn_running) return 0;
  sn_data_only = false; sn_bind_address = NULL; return sn_start(port, cb); }
int hifs_sn_tcp_start_data_only(const char *address, uint16_t port, hifs_sn_recv_cb cb)
{ if (sn_running) return -EALREADY;
  sn_data_only = true; sn_bind_address = address; return sn_start(port, cb); }
void hifs_sn_tcp_stop(void)
{
    if (!sn_running) return;
    sn_running = false;
    shutdown(sn_listen_fd, SHUT_RDWR);
    pthread_mutex_lock(&sn_cancel_mutex);
    if (sn_cancel_fd >= 0) shutdown(sn_cancel_fd, SHUT_RDWR);
    pthread_mutex_unlock(&sn_cancel_mutex);
    pthread_join(sn_thread, NULL);
    close(sn_listen_fd); sn_listen_fd = -1;
    pthread_mutex_lock(&sn_cancel_mutex);
    if (sn_cancel_fd >= 0) { close(sn_cancel_fd); sn_cancel_fd = -1; }
    pthread_mutex_unlock(&sn_cancel_mutex);
}

static int connect_to_target(uint32_t node_id)
{
    char node_host[256];
    const char *host = getenv("HIFS_STRIPE_TARGET_HOST");
    uint16_t target_port = HIFS_STRIPE_TCP_DEFAULT_PORT;
    if (!host || !*host) {
        size_t count = 0;
        const struct hive_storage_node *nodes = hifs_get_storage_nodes(&count);
        if ((!nodes || !count) && hifs_load_storage_nodes())
            nodes = hifs_get_storage_nodes(&count);
        const struct hive_storage_node *target = NULL;
        for (size_t i = 0; nodes && i < count; ++i) {
            if (nodes[i].id == node_id) {
                target = &nodes[i];
                break;
            }
        }
        if (!hifs_storage_node_endpoint(target, node_host, sizeof(node_host), &target_port))
            return -1;
        host = node_host;
    }
    /* Preserve explicit development/test endpoint overrides. */
    const char *port_env = getenv("HIFS_STRIPE_TARGET_PORT");
    if (port_env && *port_env) {
        char *endptr;
        errno = 0;
        unsigned long val = strtoul(port_env, &endptr, 10);
        if (errno || endptr == port_env || *endptr || !val || val > UINT16_MAX)
            return -1;
        target_port = (uint16_t)val;
    }
    return connect_to_host_port(host, target_port);
}

int hifs_sn_tcp_send(uint32_t storage_node_id,
                     uint32_t shard_id,
                     uint64_t estripe_id,
                     const uint8_t *data,
                     uint32_t len)
{
	if (!data || len == 0)
		return -1;

	int fd = connect_to_target(storage_node_id);
	if (fd < 0)
		return -1;

	struct stripe_msg_header hdr = {
		.storage_node_id = htonl(storage_node_id),
		.shard_id        = htonl(shard_id),
		.estripe_id      = htonll(estripe_id),
		.payload_len     = htonl(len),
	};

	ssize_t n = write(fd, &hdr, sizeof(hdr));
	if (n != (ssize_t)sizeof(hdr)) {
		close(fd);
		return -1;
	}

	size_t total = 0;
	const uint8_t *ptr = data;
	while (total < len) {
		n = write(fd, ptr + total, len - total);
		if (n < 0) {
			if (errno == EINTR)
				continue;
			close(fd);
			return -1;
		}
		total += (size_t)n;
	}

	close(fd);
	return 0;
}

int hifs_sn_tcp_fetch(uint32_t storage_node_id,
			  uint32_t shard_id,
			  const char *host,
			  uint16_t port,
			  uint64_t estripe_id,
			  uint8_t **out_data,
			  size_t *out_len)
{
	if (!out_data || !out_len || estripe_id == 0)
		return -1;

	int fd = connect_to_host_port(host, port);
	if (fd < 0)
		return -1;

	struct stripe_msg_header hdr = {
		.storage_node_id = htonl(storage_node_id),
		.shard_id        = htonl(shard_id),
		.estripe_id      = htonll(estripe_id),
		.payload_len     = htonl(0),
	};

	if (write_full(fd, &hdr, sizeof(hdr)) != (ssize_t)sizeof(hdr)) {
		close(fd);
		return -1;
	}

	if (read_full(fd, &hdr, sizeof(hdr)) != (ssize_t)sizeof(hdr)) {
		close(fd);
		return -1;
	}

	uint32_t payload_len = ntohl(hdr.payload_len);
	if (payload_len == 0) {
		close(fd);
		return -1;
	}

	uint8_t *buf = malloc(payload_len);
	if (!buf) {
		close(fd);
		return -1;
	}

	if (read_full(fd, buf, payload_len) != (ssize_t)payload_len) {
		free(buf);
		close(fd);
		return -1;
	}

	close(fd);
	*out_data = buf;
	*out_len = payload_len;
	return 0;
}

int tcp_send_file_to_new_node(const char *source_addr,
			      const char *local_path,
			      const char *new_node_addr)
{
	if (!local_path || !*local_path || !new_node_addr || !*new_node_addr)
		return -EINVAL;

	struct stat st;
	if (stat(local_path, &st) != 0)
		return -errno;
	if (!S_ISREG(st.st_mode))
		return -EINVAL;

	int file_fd = open(local_path, O_RDONLY);
	if (file_fd < 0)
		return -errno;

	char host[256];
	uint16_t port = 0;
	int rc = parse_host_port_string(new_node_addr, host, sizeof(host), &port);
	if (rc != 0) {
		close(file_fd);
		return rc;
	}

	int sock = connect_to_host_port(host, port);
	if (sock < 0) {
		int err = errno ? -errno : -ECONNREFUSED;
		close(file_fd);
		return err;
	}

	const char *src = (source_addr && *source_addr) ? source_addr : "";
	size_t src_len = strlen(src);
	size_t path_len = strlen(local_path);
	if (src_len > UINT32_MAX || path_len > UINT32_MAX) {
		close(sock);
		close(file_fd);
		return -EOVERFLOW;
	}

	struct snapshot_xfer_header hdr = {
		.magic = htonl(SNAPSHOT_XFER_MAGIC),
		.version = htons(1),
		.reserved = 0,
		.source_len = htonl((uint32_t)src_len),
		.path_len = htonl((uint32_t)path_len),
		.file_size = htonll((uint64_t)st.st_size),
	};

	if (write_full(sock, &hdr, sizeof(hdr)) != (ssize_t)sizeof(hdr)) {
		rc = -EIO;
		goto done;
	}

	if (src_len &&
	    write_full(sock, src, src_len) != (ssize_t)src_len) {
		rc = -EIO;
		goto done;
	}

	if (path_len &&
	    write_full(sock, local_path, path_len) != (ssize_t)path_len) {
		rc = -EIO;
		goto done;
	}

	rc = stream_file_over_tcp(sock, file_fd, st.st_size);

done:
	close(sock);
	close(file_fd);
	return rc;
}

static int tcp_recv_file_on_new_node(int sock_fd)
{
	if (sock_fd < 0)
		return -EINVAL;

	int rc = 0;
	struct snapshot_xfer_header wire;
	char *source = NULL;
	char *path = NULL;
	char *final_path = NULL;
	char *snap_dir = NULL;
	int file_fd = -1;
	bool snap_dir_created = false;
	bool final_ready = false;
	char tmp_template[PATH_MAX];
	bool tmp_valid = false;

	ssize_t n = read_full(sock_fd, &wire, sizeof(wire));
	if (n != (ssize_t)sizeof(wire)) {
		rc = -EIO;
		goto done;
	}

	if (ntohl(wire.magic) != SNAPSHOT_XFER_MAGIC ||
	    ntohs(wire.version) != 1) {
		rc = -EPROTO;
		goto done;
	}

	uint32_t source_len = ntohl(wire.source_len);
	uint32_t path_len = ntohl(wire.path_len);
	uint64_t file_size = ntohll(wire.file_size);

	if (source_len) {
		source = malloc((size_t)source_len + 1);
		if (!source) {
			rc = -ENOMEM;
			goto done;
		}
		if (read_full(sock_fd, source, source_len) != (ssize_t)source_len) {
			rc = -EIO;
			goto done;
		}
		source[source_len] = '\0';
	}

	if (path_len) {
		path = malloc((size_t)path_len + 1);
		if (!path) {
			rc = -ENOMEM;
			goto done;
		}
		if (read_full(sock_fd, path, path_len) != (ssize_t)path_len) {
			rc = -EIO;
			goto done;
		}
		path[path_len] = '\0';
	}

	const char *base_dir = (g_snapshot_dir && *g_snapshot_dir)
				       ? g_snapshot_dir
				       : HIVE_GUARD_SNAPSHOT_BASE_DIR;
	if (mkdir(base_dir, 0755) != 0 && errno != EEXIST) {
		rc = -errno;
		hifs_warning("tcp_recv_file_on_new_node: unable to create base_dir=%s rc=%d",
			     base_dir,
			     rc);
		goto done;
	}

	if (!path || !*path) {
		rc = -EINVAL;
		goto done;
	}
	size_t base_len = strlen(base_dir);
	const char *relative = path;
	if (path[0] == '/') {
		if (base_len == 0 ||
		    strncmp(path, base_dir, base_len) != 0 ||
		    (path[base_len] != '/' && path[base_len] != '\0')) {
			hifs_warning("tcp_recv_file_on_new_node: incoming path %s not under %s",
				     path,
				     base_dir);
			rc = -EINVAL;
			goto done;
		}
		relative = path + base_len;
		if (*relative == '/')
			++relative;
	}
	if (!relative || !*relative || snapshot_rel_path_invalid(relative)) {
		rc = -EINVAL;
		goto done;
	}

	const char *meta_name = snapshot_meta_filename();
	bool is_meta_file = (relative && strcmp(relative, meta_name) == 0);

	size_t rel_len = strlen(relative);
	bool base_has_sep = base_len > 0 && base_dir[base_len - 1] == '/';
	size_t final_len = base_len + (base_has_sep ? 0 : 1) + rel_len + 1;
	final_path = malloc(final_len);
	if (!final_path) {
		rc = -ENOMEM;
		goto done;
	}
	size_t pos = 0;
	memcpy(final_path + pos, base_dir, base_len);
	pos += base_len;
	if (!base_has_sep)
		final_path[pos++] = '/';
	memcpy(final_path + pos, relative, rel_len);
	pos += rel_len;
	final_path[pos] = '\0';

	snap_dir = strdup(final_path);
	if (!snap_dir) {
		rc = -ENOMEM;
		goto done;
	}
	char *last_slash = strrchr(snap_dir, '/');
	if (!last_slash || last_slash == snap_dir) {
		rc = -EINVAL;
		goto done;
	}
	*last_slash = '\0';

	mode_t dir_mode = is_meta_file ? 0755 : 0700;
	if (mkdir(snap_dir, dir_mode) != 0) {
		if (!(is_meta_file && errno == EEXIST)) {
			rc = (errno == EEXIST) ? -EEXIST : -errno;
			hifs_warning("tcp_recv_file_on_new_node: mkdir %s failed rc=%d",
				     snap_dir,
				     rc);
			goto done;
		}
	} else if (!is_meta_file) {
		snap_dir_created = true;
	}

	int written = snprintf(tmp_template,
			       sizeof(tmp_template),
			       "%s/.snap-incomingXXXXXX",
			       snap_dir);
	if (written < 0 || (size_t)written >= sizeof(tmp_template)) {
		rc = -ENAMETOOLONG;
		goto done;
	}

	file_fd = mkstemp(tmp_template);
	if (file_fd < 0) {
		rc = -errno;
		goto done;
	}
	tmp_valid = true;

	hifs_notice("tcp_recv_file_on_new_node: receiving %llu bytes from %s into %s",
		    (unsigned long long)file_size,
		    source ? source : "(unknown)",
		    final_path);

	uint8_t buf[256 * 1024];
	uint64_t remaining = file_size;
	while (remaining > 0) {
		size_t chunk = remaining > sizeof(buf) ? sizeof(buf) : (size_t)remaining;
		ssize_t got = read_full(sock_fd, buf, chunk);
		if (got != (ssize_t)chunk) {
			rc = (got < 0) ? -errno : -EIO;
			goto done;
		}
		if (write_full(file_fd, buf, chunk) != (ssize_t)chunk) {
			rc = -errno;
			goto done;
		}
		remaining -= chunk;
	}

	close(file_fd);
	file_fd = -1;
	if (rename(tmp_template, final_path) != 0) {
		rc = -errno;
		goto done;
	}
	tmp_valid = false;
	final_ready = true;

	if (is_meta_file) {
		hifs_notice("tcp_recv_file_on_new_node: received snapshot metadata from %s into %s",
			    source ? source : "(unknown)",
			    final_path);
		goto done;
	}

	uint64_t snap_id = 0;
	uint64_t snap_index = 0;
	rc = snapshot_ids_from_path(final_path, &snap_id, &snap_index);
	if (rc != 0) {
		hifs_warning("tcp_recv_file_on_new_node: unable to decode snap ids from %s rc=%d",
			     final_path,
			     rc);
		goto done;
	}

	struct snapshot_meta_record meta = {0};
	rc = snapshot_meta_load(base_dir, &meta);
	if (rc != 0) {
		hifs_warning("tcp_recv_file_on_new_node: missing snapshot metadata rc=%d",
			     rc);
		unlink(final_path);
		final_ready = false;
		goto done;
	}
	if (strcmp(meta.relative_path, relative) != 0 ||
	    meta.snap_id != snap_id ||
	    meta.raft_index != snap_index) {
		hifs_warning("tcp_recv_file_on_new_node: metadata mismatch rel=%s meta_rel=%s snap_id=%llu meta_id=%llu idx=%llu meta_idx=%llu",
			     relative,
			     meta.relative_path,
			     (unsigned long long)snap_id,
			     (unsigned long long)meta.snap_id,
			     (unsigned long long)snap_index,
			     (unsigned long long)meta.raft_index);
		rc = -EINVAL;
		unlink(final_path);
		final_ready = false;
		goto done;
	}

	char calc_sha[SHA256_DIGEST_LENGTH * 2 + 1];
	rc = snapshot_sha256_file_hex(final_path, calc_sha, sizeof(calc_sha));
	if (rc != 0) {
		hifs_warning("tcp_recv_file_on_new_node: unable to checksum %s rc=%d",
			     final_path,
			     rc);
		unlink(final_path);
		final_ready = false;
		goto done;
	}
	if (strcmp(calc_sha, meta.sha256) != 0) {
		hifs_warning("tcp_recv_file_on_new_node: checksum mismatch for %s expected=%s got=%s",
			     final_path,
			     meta.sha256,
			     calc_sha);
		rc = -EBADMSG;
		unlink(final_path);
		final_ready = false;
		goto done;
	}

	char restored_path[PATH_MAX];
	rc = hg_sql_snapshot_restore_artifact(base_dir,
					      g_mysqldump_path,
					      g_mysql_defaults_file,
					      g_mysql_db_name,
					      snap_id,
					      snap_index,
					      restored_path,
					      sizeof(restored_path));
	if (rc != 0) {
		hifs_warning("tcp_recv_file_on_new_node: restore failed snap_id=%llu index=%llu rc=%d",
			     (unsigned long long)snap_id,
			     (unsigned long long)snap_index,
			     rc);
		goto done;
	}

	hifs_notice("tcp_recv_file_on_new_node: restored snap_id=%llu index=%llu from %s",
		    (unsigned long long)snap_id,
		    (unsigned long long)snap_index,
		    final_path);
	
	hg_ask_to_join_cluster(storage_node_id,
			       HG_JOIN_CLUSTER_FLAG_NEW_NODE |
			       HG_JOIN_CLUSTER_FLAG_LEARNER);

done:
	if (file_fd >= 0)
		close(file_fd);
	if (tmp_valid)
		unlink(tmp_template);
	if (!final_ready && snap_dir_created && snap_dir)
		rmdir(snap_dir);
	free(snap_dir);
	free(final_path);
	free(source);
	free(path);
	close(sock_fd);
	return rc;
}

static int hg_send_join_request_to_peer(const struct hive_storage_node *peer,
					unsigned int storage_node_id,
					uint32_t join_flags)
{
	if (!peer || storage_node_id == 0)
		return -EINVAL;

	char host[256];
	bool have_host = false;
	uint16_t port = peer->stripe_port
		? peer->stripe_port
		: HIFS_STRIPE_TCP_DEFAULT_PORT;

	if (peer->address[0]) {
		uint16_t parsed_port = port;
		if (parse_host_port_string(peer->address,
					   host,
					   sizeof(host),
					   &parsed_port) == 0) {
			if (parsed_port)
				port = parsed_port;
			have_host = true;
		}
	}
	if (!have_host) {
		const char *fallback = peer->address[0]
			? peer->address
			: "127.0.0.1";
		snprintf(host, sizeof(host), "%s", fallback);
	}

	struct hg_join_cluster_request_wire req = {
		.magic = htonl(HG_JOIN_CLUSTER_MAGIC),
		.version = htons(1),
		.storage_node_id = htonl(storage_node_id),
		.flags = htonl(join_flags),
	};

	for (int attempt = 0; attempt < HG_JOIN_CLUSTER_MAX_ATTEMPTS; ++attempt) {
		int fd = connect_to_host_port(host, port);
		if (fd < 0)
			return -ECONNREFUSED;

		if (write_full(fd, &req, sizeof(req)) != (ssize_t)sizeof(req)) {
			close(fd);
			return -EIO;
		}

		int wait_rc = hg_wait_for_fd(fd, POLLIN, HG_JOIN_CLUSTER_TIMEOUT_MS);
		if (wait_rc != 0) {
			close(fd);
			if (wait_rc == -ETIMEDOUT &&
			    attempt + 1 < HG_JOIN_CLUSTER_MAX_ATTEMPTS)
				continue;
			return (wait_rc == -ETIMEDOUT) ? -EAGAIN : wait_rc;
		}

		struct hg_join_cluster_response_wire resp;
		if (read_full(fd, &resp, sizeof(resp)) != (ssize_t)sizeof(resp)) {
			close(fd);
			return -EIO;
		}
		close(fd);

		if (ntohl(resp.magic) != HG_JOIN_CLUSTER_MAGIC)
			return -EPROTO;

		uint32_t raw = ntohl((uint32_t)resp.status);
		return (int)((int32_t)raw);
	}

	return -EAGAIN;
}

static int hg_send_token_metadata_to_peer(
	const struct hive_storage_node *peer,
	const struct hive_guard_token_metadata *meta,
	uint16_t command)
{
	if (!peer || !meta)
		return -EINVAL;

	char host[256];
	bool have_host = false;
	uint16_t port = peer->stripe_port
		? peer->stripe_port
		: HIFS_STRIPE_TCP_DEFAULT_PORT;

	if (peer->address[0]) {
		uint16_t parsed_port = port;
		if (parse_host_port_string(peer->address,
					   host,
					   sizeof(host),
					   &parsed_port) == 0) {
			if (parsed_port)
				port = parsed_port;
			have_host = true;
		}
	}
	if (!have_host) {
		const char *fallback = peer->address[0]
			? peer->address
			: "127.0.0.1";
		snprintf(host, sizeof(host), "%s", fallback);
	}

	int fd = connect_to_host_port(host, port);
	if (fd < 0)
		return -EHOSTUNREACH;

	struct hg_token_metadata_payload payload;
	hg_token_metadata_payload_from_meta(&payload, meta);

	struct hg_token_metadata_header hdr = {
		.magic = htonl(HG_TOKEN_METADATA_MAGIC),
		.version = htons(HG_TOKEN_METADATA_VERSION),
		.command = htons(command),
		.payload_len = htonl((uint32_t)sizeof(payload)),
	};

	if (write_full(fd, &hdr, sizeof(hdr)) != (ssize_t)sizeof(hdr) ||
	    write_full(fd, &payload, sizeof(payload)) != (ssize_t)sizeof(payload)) {
		close(fd);
		return -EIO;
	}

	int wait_rc = hg_wait_for_fd(fd, POLLIN, HG_TOKEN_METADATA_TIMEOUT_MS);
	if (wait_rc != 0) {
		close(fd);
		return wait_rc;
	}

	struct hg_token_metadata_response resp;
	if (read_full(fd, &resp, sizeof(resp)) != (ssize_t)sizeof(resp)) {
		close(fd);
		return -EIO;
	}
	close(fd);

	if (ntohl(resp.magic) != HG_TOKEN_METADATA_MAGIC)
		return -EPROTO;

	int32_t status = (int32_t)ntohl((uint32_t)resp.status);
	return status;
}

static int hg_sn_send_setting_update_to_peer(const struct hive_storage_node *peer,
					     const char *key,
					     const char *value)
{
	if (!peer || !key || !value)
		return -EINVAL;

	char host[256];
	bool have_host = false;
	uint16_t port = peer->stripe_port
		? peer->stripe_port
		: HIFS_STRIPE_TCP_DEFAULT_PORT;

	if (peer->address[0]) {
		uint16_t parsed_port = port;
		if (parse_host_port_string(peer->address,
					   host,
					   sizeof(host),
					   &parsed_port) == 0) {
			if (parsed_port)
				port = parsed_port;
			have_host = true;
		}
	}
	if (!have_host) {
		const char *fallback = peer->address[0]
			? peer->address
			: "127.0.0.1";
		snprintf(host, sizeof(host), "%s", fallback);
	}

	int fd = connect_to_host_port(host, port);
	if (fd < 0)
		return -EHOSTUNREACH;

	struct hg_setting_msg_payload payload;
	memset(&payload, 0, sizeof(payload));
	hg_setting_copy_field(payload.key, sizeof(payload.key), key);
	hg_setting_copy_field(payload.value, sizeof(payload.value), value);

	struct hg_setting_msg_header hdr = {
		.magic = htonl(HG_SETTING_MSG_MAGIC),
		.version = htons(HG_SETTING_MSG_VERSION),
		.command = htons(HG_SETTING_MSG_CMD_UPDATE),
		.payload_len = htonl((uint32_t)sizeof(payload)),
	};

	if (write_full(fd, &hdr, sizeof(hdr)) != (ssize_t)sizeof(hdr) ||
	    write_full(fd, &payload, sizeof(payload)) != (ssize_t)sizeof(payload)) {
		close(fd);
		return -EIO;
	}

	int wait_rc = hg_wait_for_fd(fd, POLLIN, HG_SETTING_TIMEOUT_MS);
	if (wait_rc != 0) {
		close(fd);
		return wait_rc;
	}

	struct hg_setting_msg_response resp;
	if (read_full(fd, &resp, sizeof(resp)) != (ssize_t)sizeof(resp)) {
		close(fd);
		return -EIO;
	}
	close(fd);

	if (ntohl(resp.magic) != HG_SETTING_MSG_MAGIC)
		return -EPROTO;

	int32_t status = (int32_t)ntohl((uint32_t)resp.status);
	return status;
}

static int hg_sn_send_stats_to_peer(const struct hive_storage_node *peer,
				    const hg_stats_record_t *record)
{
	if (!peer || !record)
		return -EINVAL;

	char host[256];
	bool have_host = false;
	uint16_t port = peer->stripe_port
		? peer->stripe_port
		: HIFS_STRIPE_TCP_DEFAULT_PORT;

	if (peer->address[0]) {
		uint16_t parsed_port = port;
		if (parse_host_port_string(peer->address,
					   host,
					   sizeof(host),
					   &parsed_port) == 0) {
			if (parsed_port)
				port = parsed_port;
			have_host = true;
		}
	}
	if (!have_host) {
		const char *fallback = peer->address[0]
			? peer->address
			: "127.0.0.1";
		snprintf(host, sizeof(host), "%s", fallback);
	}

	int fd = connect_to_host_port(host, port);
	if (fd < 0)
		return -EHOSTUNREACH;

	struct hg_stats_wire_record payload;
	hg_stats_record_to_wire(&payload, record);

	struct hg_stats_msg_header hdr = {
		.magic = htonl(HG_STATS_MSG_MAGIC),
		.version = htons(HG_STATS_MSG_VERSION),
		.command = htons(HG_STATS_MSG_CMD_PUSH),
		.payload_len = htonl((uint32_t)sizeof(payload)),
	};

	if (write_full(fd, &hdr, sizeof(hdr)) != (ssize_t)sizeof(hdr) ||
	    write_full(fd, &payload, sizeof(payload)) != (ssize_t)sizeof(payload)) {
		close(fd);
		return -EIO;
	}

	close(fd);
	return 0;
}

static uint64_t hg_setting_now_ns(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

static uint64_t hg_setting_retry_delay_ns(void)
{
	unsigned jitter = (unsigned)(rand() %
		(HG_SETTING_RETRY_JITTER_SECONDS + 1));
	unsigned delay = HG_SETTING_RETRY_MIN_SECONDS + jitter;
	return (uint64_t)delay * 1000000000ull;
}

static void hg_setting_retry_start_thread_locked(void);

static void hg_setting_retry_wake_locked(void)
{
	pthread_cond_signal(&g_setting_retry_cv);
}

static void hg_setting_retry_schedule_locked(uint32_t node_id,
					     const char *key,
					     const char *value)
{
	if (!node_id || !key || !value)
		return;

	struct hg_setting_retry_entry *slot = NULL;
	for (size_t i = 0; i < HG_SETTING_RETRY_MAX_ENTRIES; ++i) {
		if (g_setting_retries[i].active &&
		    g_setting_retries[i].node_id == node_id &&
		    strncmp(g_setting_retries[i].key, key,
			    sizeof(g_setting_retries[i].key)) == 0) {
			slot = &g_setting_retries[i];
			break;
		}
		if (!g_setting_retries[i].active && !slot)
			slot = &g_setting_retries[i];
	}
	if (!slot)
		return;

	slot->node_id = node_id;
	hg_setting_copy_field(slot->key, sizeof(slot->key), key);
	hg_setting_copy_field(slot->value, sizeof(slot->value), value);
	slot->next_attempt_ns = hg_setting_now_ns() + hg_setting_retry_delay_ns();
	if (slot->active)
		slot->attempts++;
	else
		slot->attempts = 1;
	slot->active = true;
	hg_setting_retry_start_thread_locked();
	hg_setting_retry_wake_locked();
}

static void hg_setting_retry_schedule(uint32_t node_id,
				      const char *key,
				      const char *value)
{
	pthread_mutex_lock(&g_setting_retry_mu);
	hg_setting_retry_schedule_locked(node_id, key, value);
	pthread_mutex_unlock(&g_setting_retry_mu);
}

static void *hg_setting_retry_thread_main(void *arg)
{
	(void)arg;
	pthread_mutex_lock(&g_setting_retry_mu);
	for (;;) {
		uint64_t now = hg_setting_now_ns();
		size_t ready_idx = HG_SETTING_RETRY_MAX_ENTRIES;
		uint64_t min_wait = UINT64_MAX;
		for (size_t i = 0; i < HG_SETTING_RETRY_MAX_ENTRIES; ++i) {
			if (!g_setting_retries[i].active)
				continue;
			if (g_setting_retries[i].next_attempt_ns <= now) {
				ready_idx = i;
				break;
			}
			uint64_t wait_ns = g_setting_retries[i].next_attempt_ns - now;
			if (wait_ns < min_wait)
				min_wait = wait_ns;
		}

		if (ready_idx == HG_SETTING_RETRY_MAX_ENTRIES) {
			if (min_wait == UINT64_MAX) {
				pthread_cond_wait(&g_setting_retry_cv,
						  &g_setting_retry_mu);
				continue;
			}
			struct timespec ts;
			clock_gettime(CLOCK_REALTIME, &ts);
			uint64_t add = min_wait;
			ts.tv_sec += (time_t)(add / 1000000000ull);
			ts.tv_nsec += (long)(add % 1000000000ull);
			if (ts.tv_nsec >= 1000000000L) {
				ts.tv_sec++;
				ts.tv_nsec -= 1000000000L;
			}
			pthread_cond_timedwait(&g_setting_retry_cv,
					       &g_setting_retry_mu,
					       &ts);
			continue;
		}

		struct hg_setting_retry_entry job = g_setting_retries[ready_idx];
		g_setting_retries[ready_idx].active = false;
		pthread_mutex_unlock(&g_setting_retry_mu);

		const struct hive_storage_node *peer =
			hg_find_storage_node(job.node_id);
		int rc = -ENOENT;
		if (peer)
			rc = hg_sn_send_setting_update_to_peer(peer,
							       job.key,
							       job.value);

		pthread_mutex_lock(&g_setting_retry_mu);
		if (rc != 0) {
			job.next_attempt_ns = hg_setting_now_ns() +
					      hg_setting_retry_delay_ns();
			job.attempts++;
			job.active = true;
			g_setting_retries[ready_idx] = job;
			hg_setting_retry_wake_locked();
		}
	}

	return NULL;
}

static void hg_setting_retry_start_thread_locked(void)
{
	if (g_setting_retry_thread_started)
		return;
	pthread_t tid;
	if (pthread_create(&tid, NULL, hg_setting_retry_thread_main, NULL) == 0) {
		pthread_detach(tid);
		g_setting_retry_thread = tid;
		g_setting_retry_thread_started = true;
	}
}


int hg_ask_to_join_cluster(unsigned int storage_node_id, uint32_t join_flags)
{
	int validate_rc = hg_validate_join_request(storage_node_id);
	if (validate_rc != 0)
		return validate_rc;

	if (hg_guard_local_can_write())
		return hg_submit_join_request(storage_node_id, join_flags);

	size_t count = 0;
	const struct hive_storage_node *nodes = hifs_get_storage_nodes(&count);
	if ((!nodes || count == 0) && hifs_load_storage_nodes())
		nodes = hifs_get_storage_nodes(&count);
	if (!nodes || count == 0)
		return -ENOENT;

	int rc = -EHOSTUNREACH;
	for (size_t i = 0; i < count; ++i) {
		if (nodes[i].id == storage_node_id)
			continue;
		rc = hg_send_join_request_to_peer(&nodes[i],
						  storage_node_id,
						  join_flags);
		if (rc == -EAGAIN)
			continue;
		if (rc == 0)
			return 0;
	}
	return rc;
}

static const struct hive_storage_node *
hg_find_storage_node(unsigned int storage_node_id)
{
	size_t count = 0;
	const struct hive_storage_node *nodes = hifs_get_storage_nodes(&count);

	if ((!nodes || count == 0) && hifs_load_storage_nodes())
		nodes = hifs_get_storage_nodes(&count);
	if (!nodes || count == 0)
		return NULL;
	for (size_t i = 0; i < count; ++i) {
		if (nodes[i].id == storage_node_id)
			return &nodes[i];
	}
	return NULL;
}

static int hg_submit_join_sec_for_new_node(const struct hive_storage_node *node,
					   uint32_t join_flags)
{
	if (!node)
		return -EINVAL;

	char progress[8];
	char patch_level[16];
	snprintf(progress, sizeof(progress), "0%%");
	snprintf(patch_level,
		 sizeof(patch_level),
		 "%u",
		 (unsigned int)node->hive_patch_level);

	const char *machine_uid = node->uid[0] ? node->uid : NULL;

	struct hive_guard_join_context ctx = {
		.cluster_id = 0,
		.node_id = node->id,
		.machine_uid = machine_uid,
		.cduid = NULL,
		.node_record = node,
		.cluster_name = NULL,
		.cluster_desc = NULL,
		.cluster_state = "configuring",
		.database_state = "configured",
		.kv_state = "configured",
		.cont1_state = "configured",
		.cont2_state = "configured",
		.min_nodes_required = 1,
		.flags = join_flags,
		.first_boot_ts = NULL,
		.config_status = "node_join",
		.config_progress = progress,
		.config_message = "join-as-learner",
		.hive_version = HIFS_VERSION,
		.hive_patch_level = patch_level,
		.action = "node_join",
		.user_id = NULL,
		.node_version = node->hive_version,
		.node_patch_level = node->hive_patch_level,
		.raft_replay = 0,
	};
	return hifs_raft_submit_join_sec(&ctx);
}

int hg_acept_request_to_join_cluster(unsigned int storage_node_id,
				     uint32_t join_flags)
{
	int validate_rc = hg_validate_join_request(storage_node_id);
	if (validate_rc != 0)
		return validate_rc;
	if (!hg_guard_local_can_write())
		return -EAGAIN;

	const struct hive_storage_node *node =
		hg_find_storage_node(storage_node_id);
	if (!node)
		return -ENOENT;

	struct hive_guard_storage_update_cmd cmd = {
		.cluster_id = 0,
		.node_id = storage_node_id,
		.node = *node,
		.hive_version = node->hive_version,
		.hive_patch_level = node->hive_patch_level,
	};

	hifs_notice("join request accepted for storage node %u",
		    storage_node_id);
	int rc = hifs_raft_submit_storage_update(&cmd);
	if (rc != 0) {
		hifs_warning("failed to submit storage node %u join rc=%d",
			     storage_node_id,
			     rc);
		return rc;
	}

	if (join_flags & HG_JOIN_CLUSTER_FLAG_NEW_NODE) {
		int join_rc = hg_submit_join_sec_for_new_node(node, join_flags);
		if (join_rc != 0) {
			hifs_warning("failed to submit learner join for node %u rc=%d",
				     storage_node_id,
				     join_rc);
			return join_rc;
		}
	}
	return 0;
}

int hg_send_token_metadata_to_leader(
	const struct hive_guard_token_metadata *meta)
{
	if (!meta)
		return -EINVAL;

	if (hg_guard_local_can_write())
		return hg_submit_token_metadata_request(
			HG_TOKEN_METADATA_CMD_STORE,
			meta);

	size_t count = 0;
	const struct hive_storage_node *nodes = hifs_get_storage_nodes(&count);
	if ((!nodes || count == 0) && hifs_load_storage_nodes())
		nodes = hifs_get_storage_nodes(&count);
	if (!nodes || count == 0)
		return -ENOENT;

	int rc = -EHOSTUNREACH;
	for (size_t i = 0; i < count; ++i) {
		const struct hive_storage_node *peer = &nodes[i];
		if (!peer->id || peer->id == storage_node_id)
			continue;

		int send_rc = hg_send_token_metadata_to_peer(
			peer,
			meta,
			HG_TOKEN_METADATA_CMD_STORE);
		if (send_rc == 0)
			return 0;
		if (send_rc == -EAGAIN)
			continue;
		rc = send_rc;
	}
	return rc;
}

int hg_sn_broadcast_setting_update(const char *key, const char *value)
{
	if (!key || !value || !*key)
		return -EINVAL;

	size_t count = 0;
	const struct hive_storage_node *nodes = hifs_get_storage_nodes(&count);
	if ((!nodes || count == 0) && hifs_load_storage_nodes())
		nodes = hifs_get_storage_nodes(&count);
	if (!nodes || count == 0)
		return 0;

	for (size_t i = 0; i < count; ++i) {
		const struct hive_storage_node *peer = &nodes[i];
		if (!peer->id || peer->id == storage_node_id)
			continue;
		int rc = hg_sn_send_setting_update_to_peer(peer, key, value);
		if (rc != 0)
			hg_setting_retry_schedule(peer->id, key, value);
	}
	return 0;
}

int hg_sn_broadcast_stats(const struct hg_stats_record *record)
{
	if (!record || !record->node_id)
		return 0;

	size_t count = 0;
	const struct hive_storage_node *nodes = hifs_get_storage_nodes(&count);
	if ((!nodes || count == 0) && hifs_load_storage_nodes())
		nodes = hifs_get_storage_nodes(&count);
	if (!nodes || count == 0)
		return 0;

	for (size_t i = 0; i < count; ++i) {
		const struct hive_storage_node *peer = &nodes[i];
		if (!peer->id || peer->id == record->node_id)
			continue;
		(void)hg_sn_send_stats_to_peer(peer, record);
	}
	return 0;
}
