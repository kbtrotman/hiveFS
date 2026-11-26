/**
 * HiveFS
 *
 * Hive Mind Filesystem
 * By K. B. Trotman
 * License: GNU GPL as of 2023
 *
 */

/**
 * HiveFS - hive_guard_auth
 *
 * The keypair creator (access) and certificate (authenticator)
 * management routines for hiveFS. This also will need to include
 * user and group managmenet as they relate to tokens and certs.
 * It also includes the token generator for the API backend to
 * register new clients.
 * 
 * Basically, this is client access, node access, and RBAC.
 * 
 */
#include "../common/hive_common_sql_policy.h"
#include "hive_guard_auth.h"
#include "hive_guard_sql.h"
#include "hive_guard_sock.h"
#include "hive_guard_sn_tcp.h"
#include "../common/hive_common.h"
#include "../../hifs_shared_defs.h"

#include <fcntl.h>
#include <limits.h>
#include <stdbool.h>
#include <sys/stat.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <fcntl.h>
#include <stdint.h>
#include <sys/random.h>

// Base64url alphabet (RFC 4648 §5): A–Z a–z 0–9 - _
static const char B64URL_ALPHABET[64] =
  "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";


// Best-effort explicit zeroing (won't be optimized away on most modern toolchains)
static void secure_bzero(void *p, size_t n) {
#if defined(__STDC_LIB_EXT1__)
  memset_s(p, n, 0, n);
#else
  volatile unsigned char *vp = (volatile unsigned char *)p;
  while (n--) *vp++ = 0;
#endif
}

static int os_csprng_bytes(uint8_t *buf, size_t len) {
  size_t off = 0;
#if defined(__linux__)
  // getrandom() is ideal on Linux
  while (off < len) {
    ssize_t r = getrandom(buf + off, len - off, 0);
    if (r < 0) {
      if (errno == EINTR) continue;
      // If getrandom isn't available in this environment, fall back below.
      break;
    }
    off += (size_t)r;
  }
  if (off == len) return 0;
  // else fall through to /dev/urandom fallback
#endif

  int fd = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
  if (fd < 0) return -1;

  off = 0;
  while (off < len) {
    ssize_t r = read(fd, buf + off, len - off);
    if (r < 0) {
      if (errno == EINTR) continue;
      close(fd);
      return -1;
    }
    if (r == 0) { // unexpected EOF
      close(fd);
      return -1;
    }
    off += (size_t)r;
  }
  close(fd);
  return 0;
}

// Encodes exactly in_len bytes to base64url without '=' padding.
// out must have capacity >= ((in_len + 2) / 3) * 4 + 1
static size_t base64url_encode_nopad(const uint8_t *in, size_t in_len, char *out) {
  size_t i = 0, o = 0;

  while (i + 3 <= in_len) {
    uint32_t v = ((uint32_t)in[i] << 16) | ((uint32_t)in[i+1] << 8) | (uint32_t)in[i+2];
    out[o++] = B64URL_ALPHABET[(v >> 18) & 0x3F];
    out[o++] = B64URL_ALPHABET[(v >> 12) & 0x3F];
    out[o++] = B64URL_ALPHABET[(v >>  6) & 0x3F];
    out[o++] = B64URL_ALPHABET[(v >>  0) & 0x3F];
    i += 3;
  }

  // Handle tail (1 or 2 bytes) with no padding emitted
  size_t rem = in_len - i;
  if (rem == 1) {
    uint32_t v = ((uint32_t)in[i] << 16);
    out[o++] = B64URL_ALPHABET[(v >> 18) & 0x3F];
    out[o++] = B64URL_ALPHABET[(v >> 12) & 0x3F];
    // Normally would emit "==", but we omit padding -> stop here
  } else if (rem == 2) {
    uint32_t v = ((uint32_t)in[i] << 16) | ((uint32_t)in[i+1] << 8);
    out[o++] = B64URL_ALPHABET[(v >> 18) & 0x3F];
    out[o++] = B64URL_ALPHABET[(v >> 12) & 0x3F];
    out[o++] = B64URL_ALPHABET[(v >>  6) & 0x3F];
    // Normally would emit "=", but we omit padding -> stop here
  }

  out[o] = '\0';
  return o;
}

static struct hive_guard_token_metadata g_last_token_meta;

static int hive_guard_uuid_v4(char out[HIVE_GUARD_UUID_STR_LEN]) {
  if (!out)
    return -1;

  int fd = open("/proc/sys/kernel/random/uuid", O_RDONLY | O_CLOEXEC);
  if (fd < 0)
    return -1;

  size_t off = 0;
  while (off < HIVE_GUARD_UUID_STR_LEN - 1) {
    ssize_t r = read(fd, out + off, (HIVE_GUARD_UUID_STR_LEN - 1) - off);
    if (r < 0) {
      if (errno == EINTR)
        continue;
      close(fd);
      return -1;
    }
    if (r == 0)
      break;
    off += (size_t)r;
  }
  close(fd);

  while (off > 0 && (out[off - 1] == '\n' || out[off - 1] == '\r'))
    --off;

  if (off != HIVE_GUARD_UUID_STR_LEN - 1)
    return -1;

  out[off] = '\0';
  return 0;
}

static int hive_guard_format_iso8601(time_t when,
                                     char out[HIVE_GUARD_TOKEN_TS_LEN]) {
  struct tm tm_utc;

  if (!out)
    return -1;
  if (!gmtime_r(&when, &tm_utc))
    return -1;
  int written = snprintf(out,
                         HIVE_GUARD_TOKEN_TS_LEN,
                         "%04d-%02d-%02dT%02d:%02d:%02dZ",
                         tm_utc.tm_year + 1900,
                         tm_utc.tm_mon + 1,
                         tm_utc.tm_mday,
                         tm_utc.tm_hour,
                         tm_utc.tm_min,
                         tm_utc.tm_sec);
  return (written > 0 &&
          (size_t)written < HIVE_GUARD_TOKEN_TS_LEN) ? 0 : -1;
}

int hive_guard_generate_token_metadata(struct hive_guard_token_metadata *meta) {
  struct hive_guard_token_metadata local;
  if (meta)
    local = *meta;
  else
    memset(&local, 0, sizeof(local));
  struct timespec ts;

  if (hive_guard_uuid_v4(local.tid) != 0)
    return -1;
  if (local.host_uuid[0] == '\0' &&
      hive_guard_uuid_v4(local.host_uuid) != 0)
    return -1;
  if (clock_gettime(CLOCK_REALTIME, &ts) != 0) {
    time_t fallback = time(NULL);
    if (fallback == (time_t)-1)
      return -1;
    ts.tv_sec = fallback;
    ts.tv_nsec = 0;
  }

  time_t now = (time_t)ts.tv_sec;
  if (local.issued_at[0] == '\0') {
    if (hive_guard_format_iso8601(now, local.issued_at) != 0)
      return -1;
  }
  if (local.approved_at[0] == '\0')
    memcpy(local.approved_at, local.issued_at, sizeof(local.approved_at));

  if (local.expires_at[0] == '\0') {
    int64_t now_sec = (int64_t)ts.tv_sec;
    int64_t expires_sec = now_sec + (int64_t)HIVE_GUARD_TOKEN_EXPIRY_SECS;
    if (expires_sec < now_sec)
      expires_sec = now_sec;
    time_t expires = (time_t)expires_sec;
    if (hive_guard_format_iso8601(expires, local.expires_at) != 0)
      return -1;
  }

  g_last_token_meta = local;
  if (meta)
    *meta = local;

  return 0;
}

const struct hive_guard_token_metadata *
hive_guard_get_last_token_metadata(void) {
  return g_last_token_meta.tid[0] ? &g_last_token_meta : NULL;
}

// Public API: generate a 256-bit token as base64url (no padding).
// out must be at least 44 bytes:
// - 32 bytes -> base64 length ceil(32/3)*4 = 44, minus 1 padding char => 43
// - plus NUL => 44
int hive_guard_generate_node_token(char out[44],
                                   struct hive_guard_token_metadata *meta) {
  uint8_t raw[32];

  if (hive_guard_generate_token_metadata(meta) != 0)
    return -1;

  if (os_csprng_bytes(raw, sizeof(raw)) != 0) {
    secure_bzero(raw, sizeof(raw));
    return -1;
  }

  size_t n = base64url_encode_nopad(raw, sizeof(raw), out);

  // Expect 43 chars for 32 bytes when omitting '=' padding
  if (n != 43) {
    secure_bzero(raw, sizeof(raw));
    secure_bzero(out, 44);
    return -1;
  }

  if (meta) {
    size_t copy = n;
    if (copy >= sizeof(meta->bootstrap_token))
      copy = sizeof(meta->bootstrap_token) - 1;
    memcpy(meta->bootstrap_token, out, copy);
    meta->bootstrap_token[copy] = '\0';
    g_last_token_meta = *meta;
  }

  const struct hive_guard_token_metadata *meta_to_send =
      meta ? meta : hive_guard_get_last_token_metadata();
  if (meta_to_send &&
      hg_send_token_metadata_to_leader(meta_to_send) != 0) {
    secure_bzero(raw, sizeof(raw));
    if (out)
      secure_bzero(out, 44);
    return -1;
  }
  secure_bzero(raw, sizeof(raw));
  return 0;
}

static void ensure_pki_directories(void)
{
	const char *dirs[] = {
		HIVE_PKI_DIR,
		HIVE_NODE_CERT_DIR,
		HIVE_CERT_DIR,
		NULL
	};

	for (size_t i = 0; dirs[i]; ++i) {
		if (mkdir(dirs[i], 0700) == 0 || errno == EEXIST)
			continue;
		fprintf(stderr,
			"bootstrap: failed to create %s: %s\n",
			dirs[i],
			strerror(errno));
	}
}

static bool build_cert_path(char *dst, size_t dst_len,
			    const char *dir, const char *uid,
			    const char *suffix)
{
	if (!dst || dst_len == 0 || !dir || !uid || !suffix)
		return false;
	int written = snprintf(dst, dst_len, "%s/%s%s", dir, uid, suffix);

	return written >= 0 && (size_t)written < dst_len;
}

static void touch_empty_file(const char *path)
{
	if (!path || !*path)
		return;
	int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0600);

	if (fd >= 0)
		close(fd);
	else
		fprintf(stderr,
			"bootstrap: failed to create %s: %s\n",
			path,
			strerror(errno));
}

int add_node_join_token(uint32_t node_id, const char *token)
{
    if(hifs_sql_runtime_blocked()) { errno=EOPNOTSUPP; return -EOPNOTSUPP; }
	(void)node_id;

	if (!token || !*token)
		return 0;
	if (!sqldb.conn || !hbc.storage_node_uid[0])
		return -1;

	char sql_query[1024];
	char token_sql[HIVE_BOOTSTRAP_MSG_MAX * 2 + 1];
	char uid_sql[sizeof(hbc.storage_node_uid) * 2 + 1];
	unsigned long token_len = (unsigned long)strlen(token);
	unsigned long uid_len =
		(unsigned long)strlen(hbc.storage_node_uid);

	if (token_len >= (sizeof(token_sql) - 1) / 2)
		return -1;

	mysql_real_escape_string(sqldb.conn,
				 token_sql,
				 token,
				 token_len);
	mysql_real_escape_string(sqldb.conn,
				 uid_sql,
				 hbc.storage_node_uid,
				 uid_len);

	int written = snprintf(sql_query, sizeof(sql_query),
			       SQL_HOST_TOKEN_INSERT_NODE_JOIN,
			       token_sql,
			       uid_sql);

	if (written < 0 || (size_t)written >= sizeof(sql_query))
		return -1;

	if (hifs_sql_real_query(sqldb.conn, sql_query, (unsigned long)written) != 0) {
		fprintf(stderr, "bootstrap: failed to add node add token: %s\n",
			mysql_error(sqldb.conn));
		return -1;
	}

	return 0;
}

int add_node_mtls_token(const struct hive_storage_node *node)
{
    if(hifs_sql_runtime_blocked()) { errno=EOPNOTSUPP; return -EOPNOTSUPP; }
	if (!node || !sqldb.conn || !node->uid[0])
		return -1;

	char key_path[PATH_MAX];
	char cert_path[PATH_MAX];
	char csr_path[PATH_MAX];
	char *priv_sql = NULL;
	char *pub_sql = NULL;
	char *sql_query = NULL;
	int rc = -1;

	ensure_pki_directories();
	if (!build_cert_path(key_path, sizeof(key_path),
			     HIVE_NODE_CERT_DIR, node->uid, ".key"))
		goto cleanup;
	if (!build_cert_path(cert_path, sizeof(cert_path),
			     HIVE_NODE_CERT_DIR, node->uid, ".crt"))
		goto cleanup;
	if (!build_cert_path(csr_path, sizeof(csr_path),
			     HIVE_CERT_DIR, node->uid, ".csr"))
		goto cleanup;

	if (hive_guard_request_node_cert(node,
					 key_path,
					 csr_path,
					 cert_path) != 0) {
		int saved_err = errno;

		fprintf(stderr,
			"bootstrap: certmonger request failed for %s: %s\n",
			node->uid,
			strerror(saved_err));
		errno = saved_err;
	}

	touch_empty_file(key_path);
	touch_empty_file(cert_path);
	touch_empty_file(csr_path);

	const char *serial_src = node->serial[0] ? node->serial : node->uid;
	const char *name_src = node->name[0] ? node->name : node->uid;

	char serial_sql[sizeof(node->serial) * 2 + 1];
	char name_sql[sizeof(node->name) * 2 + 1];
	char uid_sql[sizeof(node->uid) * 2 + 1];

	unsigned long serial_len = (unsigned long)strlen(serial_src);
	unsigned long name_len = (unsigned long)strlen(name_src);
	unsigned long uid_len = (unsigned long)strlen(node->uid);

	unsigned long serial_sql_len = mysql_real_escape_string(
		sqldb.conn, serial_sql, serial_src, serial_len);
	serial_sql[serial_sql_len] = '\0';
	unsigned long name_sql_len = mysql_real_escape_string(
		sqldb.conn, name_sql, name_src, name_len);
	name_sql[name_sql_len] = '\0';
	unsigned long uid_sql_len = mysql_real_escape_string(
		sqldb.conn, uid_sql, node->uid, uid_len);
	uid_sql[uid_sql_len] = '\0';

	size_t priv_len = strlen(key_path);
	size_t pub_len = strlen(cert_path);

	priv_sql = malloc(priv_len * 2 + 1);
	pub_sql = malloc(pub_len * 2 + 1);
	if (!priv_sql || !pub_sql)
		goto cleanup;

	unsigned long priv_sql_len = mysql_real_escape_string(
		sqldb.conn, priv_sql, key_path, (unsigned long)priv_len);
	priv_sql[priv_sql_len] = '\0';
	unsigned long pub_sql_len = mysql_real_escape_string(
		sqldb.conn, pub_sql, cert_path, (unsigned long)pub_len);
	pub_sql[pub_sql_len] = '\0';

	size_t query_len = sizeof(SQL_HOST_AUTH_UPSERT_CERT) +
			   serial_sql_len + uid_sql_len + name_sql_len +
			   priv_sql_len + pub_sql_len + 64;
	sql_query = malloc(query_len);
	if (!sql_query)
		goto cleanup;

	int written = snprintf(sql_query, query_len,
			       SQL_HOST_AUTH_UPSERT_CERT,
			       serial_sql,
			       uid_sql,
			       name_sql,
			       priv_sql,
			       pub_sql,
			       NODE_CERT_VALID_DAYS);
	if (written < 0 || (size_t)written >= query_len)
		goto cleanup;

	if (hifs_sql_real_query(sqldb.conn, sql_query,
			     (unsigned long)written) != 0) {
		fprintf(stderr,
			"bootstrap: failed to persist node certificate: %s\n",
			mysql_error(sqldb.conn));
		goto cleanup;
	}

	rc = 0;

cleanup:
	free(sql_query);
	free(priv_sql);
	free(pub_sql);
	return rc;
}

int update_node_for_add(struct hive_storage_node *local)
{
    if(hifs_sql_runtime_blocked()) { errno=EOPNOTSUPP; return -EOPNOTSUPP; }
	if (!local)
		return -1;
	const uint64_t requested_node_id = hbc.storage_node_id;
	bool is_join = (g_pending_request_type == BOOTSTRAP_REQ_NODE_JOIN);
	if (hifs_update_node_for_add(&hbc, local, is_join, requested_node_id) != 0)
		return -1;

	add_node_join_token(hbc.storage_node_id, hbc.bootstrap_token);
	add_node_mtls_token(local);

	unsigned int status_pct = g_status_percent;
	if (status_pct > 100)
		status_pct = 100;
	char progress_pct[8];
	snprintf(progress_pct, sizeof(progress_pct), "%u%%", status_pct);
	char patch_level_str[8];
	snprintf(patch_level_str, sizeof(patch_level_str), "%04u",
		 (unsigned)hbc.storage_node_hive_patch_level);
	struct hive_guard_join_context join_ctx = {
		.cluster_id = hbc.cluster_id,
		.node_id = hbc.storage_node_id,
		.machine_uid = hbc.storage_node_uid,
		.cduid = hbc.storage_node_cduid,
		.node_record = local,
		.cluster_name = NULL,
		.cluster_desc = NULL,
		.cluster_state = hbc.cluster_state,
		.database_state = hbc.database_state,
		.kv_state = hbc.kv_state,
		.cont1_state = hbc.cont1_state,
		.cont2_state = hbc.cont2_state,
		.min_nodes_required = hbc.min_nodes_req,
		.flags = 0,
		.first_boot_ts = hbc.first_boot_ts,
		.config_status = g_config_state,
		.config_progress = progress_pct,
		.config_message = g_status_message,
		.hive_version = HIFS_VERSION,
		.hive_patch_level = patch_level_str,
		.user_id = NULL,
		.node_version = hbc.storage_node_hive_version,
		.node_patch_level = hbc.storage_node_hive_patch_level,
	};
	if (hbc.storage_node_id == 1) {
		fprintf(stdout,
			"bootstrap: first node (id=%u) added to cluster (id=%llu)\n",
			hbc.storage_node_id,
			(unsigned long long)hbc.cluster_id);
		fflush(stdout);
	} else {
		fprintf(stdout,
			"bootstrap: node (id=%u) added to cluster (id=%llu)\n",
			hbc.storage_node_id,
			(unsigned long long)hbc.cluster_id);
		fflush(stdout);

		if (hive_guard_distribute_node_tokens(&join_ctx) != 0)
			fprintf(stderr,
				"bootstrap: failed to distribute node tokens to existing nodes\n");
	}
	return 0;
}
