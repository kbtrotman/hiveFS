/**
 * HiveFS
 *
 * Hive Mind Filesystem
 * By K. B. Trotman
 * License: GNU GPL as of 2023
 *
 */
// hifs_erasure.c

#include <errno.h>
#include <stdbool.h>
#include <rocksdb/c.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <endian.h>
#include <openssl/evp.h>
#include <openssl/sha.h>
#include "hive_guard.h"
#include "hive_guard_kv.h"
#include "hive_guard_sn_tcp.h"
#include "hive_guard_sql.h"
#include "hive_guard_raft.h"
#include "hive_guard_erasure_code.h"

typedef struct {
    int desc;
    size_t k;
    size_t m;
    size_t w;
    int checksum;
    int initialized;
} ec_ctx_t;

static ec_ctx_t g_ec = { .desc = -1, .initialized = 0 };
static bool g_ec_fallback = false;
static bool g_ec_disabled = HIFS_DEBUG_DISABLE_EC ? true : false;
static bool g_ec_disable_checked = HIFS_DEBUG_DISABLE_EC ? true : false;
static bool g_ec_warning_emitted = false;
int last_node_in_cascade;
int cascade_length;

/* ======================= Internal helpers ======================= */

static bool hifs_sha256_digest_bytes(const void *buf,
                                     size_t len,
                                     uint8_t out[SHA256_DIGEST_LENGTH])
{
    unsigned int digest_len = 0;

    if (!out)
        return false;

    if (EVP_Digest(buf,
                   len,
                   out,
                   &digest_len,
                   EVP_sha256(),
                   NULL) != 1) {
        return false;
    }

    return digest_len == SHA256_DIGEST_LENGTH;
}

static void hifs_ec_check_disable_flag(void)
{
    if (g_ec_disable_checked)
        return;
    g_ec_disable_checked = true;
    if (HIFS_DEBUG_DISABLE_EC) {
        g_ec_disabled = true;
        g_ec_fallback = true;
        fprintf(stderr, "hivefs: Erasure coding disabled via HIFS_DEBUG_DISABLE_EC\n");
        return;
    }
    const char *env = getenv("HIVE_GUARD_DISABLE_EC");
    if (env && (*env == '1' || *env == 'y' || *env == 'Y' || *env == 't' || *env == 'T')) {
        g_ec_disabled = true;
        g_ec_fallback = true;
        fprintf(stderr, "hivefs: Erasure coding disabled via HIVE_GUARD_DISABLE_EC\n");
    }
}

static int hicomm_ec_ensure_initialized(size_t k, size_t m, size_t w, int checksum)
{
#if HIFS_DEBUG_DISABLE_EC
    (void)k; (void)m; (void)w; (void)checksum;
    return 0;
#endif
    hifs_ec_check_disable_flag();

    if (g_ec_disabled)
        return 0;

    if (g_ec_fallback)
        return 0;

    if (g_ec.initialized) {
        /* Reuse if params match; otherwise re-init */
        if (g_ec.k == k && g_ec.m == m && g_ec.w == w && g_ec.checksum == checksum)
            return 0;

        liberasurecode_instance_destroy(g_ec.desc);
        g_ec.desc = -1;
        g_ec.initialized = 0;
    }

    ec_backend_id_t backend = EC_BACKEND_ISA_L_RS_VAND;
    if (!liberasurecode_backend_available(backend)) {
        if (!g_ec_warning_emitted) {
            fprintf(stderr, "ISA-L backend not available (plugin or isa-l missing?)\n");
            g_ec_warning_emitted = true;
        }
        g_ec_fallback = true;
        return 0;
    }

    struct ec_args args = {0};
    args.k  = (int)k;
    args.m  = (int)m;
    args.w  = (int)w;
    args.hd = (int)m;           /* RS codes: hd == m */
    args.ct = checksum;

    int desc = liberasurecode_instance_create(backend, &args);
    if (desc <= 0) {
        if (!g_ec_warning_emitted) {
            fprintf(stderr, "liberasurecode_instance_create failed\n");
            g_ec_warning_emitted = true;
        }
        g_ec_fallback = true;
        return 0;
    }

    g_ec.desc      = desc;
    g_ec.k         = k;
    g_ec.m         = m;
    g_ec.w         = w;
    g_ec.checksum  = checksum;
    g_ec.initialized = 1;
    return 0;
}

/* One-liner that always initializes with the module's profile */
int hifs_ec_ensure_init(void)
{
    return hicomm_ec_ensure_initialized(HIFS_EC_K, HIFS_EC_M, HIFS_EC_W, HIFS_EC_CHECKSUM);
}

/* ======================= Public API ======================= */

int hicomm_erasure_coding_init(void)
{
#if HIFS_DEBUG_DISABLE_EC
    fprintf(stderr, "hivefs: Erasure coding disabled via HIFS_DEBUG_DISABLE_EC\n");
    return 0;
#endif
    return hifs_ec_ensure_init();
}

int hicomm_erasure_coding_cleanup(void)
{
#if HIFS_DEBUG_DISABLE_EC
    return 0;
#endif
    if (g_ec_fallback) {
        g_ec_fallback = false;
        return 0;
    }
    if (!g_ec.initialized) return 0;
    liberasurecode_instance_destroy(g_ec.desc);
    g_ec.desc = -1;
    g_ec.initialized = 0;
    return 0;
}

static int fallback_encode(const uint8_t *data, size_t data_len,
                           uint8_t **encoded_chunks, size_t *chunk_size)
{
    const size_t total = HIFS_EC_K + HIFS_EC_M;

    for (size_t i = 0; i < total; ++i) {
        encoded_chunks[i] = (uint8_t *)malloc(data_len);
        if (!encoded_chunks[i]) {
            for (size_t j = 0; j < i; ++j) {
                free(encoded_chunks[j]);
                encoded_chunks[j] = NULL;
            }
            return -1;
        }
        memcpy(encoded_chunks[i], data, data_len);
    }

    *chunk_size = data_len;
    return 0;
}

static int fallback_decode_common(uint8_t **encoded_chunks,
                                  size_t chunk_size,
                                  uint8_t *decoded_data,
                                  size_t *data_len)
{
    const size_t total = HIFS_EC_K + HIFS_EC_M;
    uint8_t *src = NULL;

    for (size_t i = 0; i < total; ++i) {
        if (encoded_chunks[i]) {
            src = encoded_chunks[i];
            break;
        }
    }

    if (!src)
        return -1;

    if (*data_len < chunk_size) {
        *data_len = chunk_size;
        return -2;
    }

    memcpy(decoded_data, src, chunk_size);
    *data_len = chunk_size;
    return 0;
}

static bool hifs_ec_build_plain_stripes(const uint8_t *buf, uint32_t len,
                                        enum hifs_hash_algorithm algo,
                                        struct hifs_ec_stripe_set *out)
{
    const size_t total = HIFS_EC_K + HIFS_EC_M;

    if (!buf || !out || len == 0 || len > HIFS_DEFAULT_BLOCK_SIZE)
        return false;
    if (algo != HIFS_HASH_ALGO_SHA256) {
        hifs_warning("Unsupported hash algorithm %u", (unsigned)algo);
        return false;
    }

    memset(out, 0, sizeof(*out));

    out->chunks = calloc(total, sizeof(uint8_t *));
    if (!out->chunks)
        return false;

    for (size_t i = 0; i < total; ++i) {
        out->chunks[i] = (uint8_t *)malloc(len);
        if (!out->chunks[i]) {
            for (size_t j = 0; j < i; ++j)
                free(out->chunks[j]);
            free(out->chunks);
            memset(out, 0, sizeof(*out));
            return false;
        }
        memcpy(out->chunks[i], buf, len);
    }

    out->chunk_count = total;
    out->chunk_len = len;
    out->hash_algo = algo;

    unsigned char digest[SHA256_DIGEST_LENGTH];

    if (!hifs_sha256_digest_bytes(buf, len, digest)) {
        for (size_t i = 0; i < total; ++i)
            free(out->chunks[i]);
        free(out->chunks);
        memset(out, 0, sizeof(*out));
        return false;
    }
    memcpy(out->hash, digest, sizeof(out->hash));

    return true;
}

/*
 * ENCODE:
 * - Caller supplies:
 *     - num_data_chunks (=k) and num_parity_chunks (=m) — validated against module profile
 *     - encoded_chunks: array of size k+m (we malloc() each element)
 * - We set:
 *     - *chunk_size to per-fragment size (including metadata)
 * - Returns 0 on success; negative on error.
 */
int hicomm_erasure_coding_encode(const uint8_t *data, size_t data_len,
                                 uint8_t **encoded_chunks, size_t *chunk_size,
                                 size_t num_data_chunks, size_t num_parity_chunks)
{
    if (!data || !encoded_chunks || !chunk_size) return -1;

    /* Enforce single profile to avoid mismatches and needless re-inits */
    if (num_data_chunks != HIFS_EC_K || num_parity_chunks != HIFS_EC_M) {
        fprintf(stderr, "encode: (k,m) mismatch (got %zu,%zu; expected %d,%d)\n",
                num_data_chunks, num_parity_chunks, HIFS_EC_K, HIFS_EC_M);
        return -1;
    }

#if HIFS_DEBUG_DISABLE_EC
    return fallback_encode(data, data_len, encoded_chunks, chunk_size);
#endif
    if (hifs_ec_ensure_init() != 0) return -1;
    if (g_ec_fallback)
        return fallback_encode(data, data_len, encoded_chunks, chunk_size);

    char **data_frags = NULL, **parity_frags = NULL;
    uint64_t frag_len = 0;

    int rc = liberasurecode_encode(g_ec.desc,
                                   (const char *)data, (uint64_t)data_len,
                                   &data_frags, &parity_frags, &frag_len);
    if (rc != 0) {
        fprintf(stderr, "encode failed (rc=%d)\n", rc);
        return -1;
    }

    const size_t total = HIFS_EC_K + HIFS_EC_M;
    for (size_t i = 0; i < total; ++i) {
        const char *src = (i < HIFS_EC_K) ? data_frags[i] : parity_frags[i - HIFS_EC_K];
        encoded_chunks[i] = (uint8_t *)malloc(frag_len);
        if (!encoded_chunks[i]) {
            fprintf(stderr, "malloc failed for fragment %zu\n", i);
            for (size_t j = 0; j < i; ++j) { free(encoded_chunks[j]); encoded_chunks[j] = NULL; }
            liberasurecode_encode_cleanup(g_ec.desc, data_frags, parity_frags);
            return -1;
        }
        memcpy(encoded_chunks[i], src, (size_t)frag_len);
    }
    *chunk_size = (size_t)frag_len;

    liberasurecode_encode_cleanup(g_ec.desc, data_frags, parity_frags);
    return 0;
}

/*
 * DECODE (all fragments present)
 * - encoded_chunks: array of size k+m, none NULL
 * - chunk_size: size returned by encode
 * - decoded_data: caller buffer
 * - *data_len: in=capacity, out=actual size; returns -2 if capacity too small (and sets required size)
 */
int hicomm_erasure_coding_decode(uint8_t **encoded_chunks, size_t chunk_size,
                                 size_t num_data_chunks, size_t num_parity_chunks,
                                 uint8_t *decoded_data, size_t *data_len)
{
    if (!encoded_chunks || !decoded_data || !data_len) return -1;
    if (num_data_chunks != HIFS_EC_K || num_parity_chunks != HIFS_EC_M) {
        fprintf(stderr, "decode: (k,m) mismatch (got %zu,%zu; expected %d,%d)\n",
                num_data_chunks, num_parity_chunks, HIFS_EC_K, HIFS_EC_M);
        return -1;
    }
#if HIFS_DEBUG_DISABLE_EC
    return fallback_decode_common(encoded_chunks, chunk_size, decoded_data, data_len);
#endif
    if (hifs_ec_ensure_init() != 0) return -1;
    if (g_ec_fallback)
        return fallback_decode_common(encoded_chunks, chunk_size, decoded_data, data_len);

    const size_t total = HIFS_EC_K + HIFS_EC_M;

    /* Build "available" array (library expects char** of length k+m) */
    char **available = (char **)calloc(total, sizeof(char *));
    if (!available) return -1;
    for (size_t i = 0; i < total; ++i) available[i] = (char *)encoded_chunks[i];

    char *decoded = NULL;
    uint64_t decoded_len = 0;

    int rc = liberasurecode_decode(g_ec.desc, available, (int)total,
                                   (uint64_t)chunk_size,
                                   /*force_metadata_checks=*/1,
                                   &decoded, &decoded_len);
    free(available);

    if (rc != 0) {
        fprintf(stderr, "decode failed (rc=%d)\n", rc);
        return -1;
    }

    if ((size_t)decoded_len > *data_len) {
        *data_len = (size_t)decoded_len;
        liberasurecode_decode_cleanup(g_ec.desc, decoded);
        return -2; /* insufficient capacity */
    }

    memcpy(decoded_data, decoded, (size_t)decoded_len);
    *data_len = (size_t)decoded_len;

    liberasurecode_decode_cleanup(g_ec.desc, decoded);
    return 0;
}

/*
 * REBUILD from partial (some fragments missing: pass NULLs)
 * - same return rules as normal decode
 */
int hicomm_erasure_coding_rebuild_from_partial(uint8_t **encoded_chunks, size_t chunk_size,
                                               size_t num_data_chunks, size_t num_parity_chunks,
                                               uint8_t *decoded_data, size_t *data_len)
{
    if (!encoded_chunks || !decoded_data || !data_len) return -1;
    if (num_data_chunks != HIFS_EC_K || num_parity_chunks != HIFS_EC_M) {
        fprintf(stderr, "rebuild: (k,m) mismatch (got %zu,%zu; expected %d,%d)\n",
                num_data_chunks, num_parity_chunks, HIFS_EC_K, HIFS_EC_M);
        return -1;
    }
#if HIFS_DEBUG_DISABLE_EC
    return fallback_decode_common(encoded_chunks, chunk_size, decoded_data, data_len);
#endif
    if (hifs_ec_ensure_init() != 0) return -1;
    if (g_ec_fallback)
        return fallback_decode_common(encoded_chunks, chunk_size, decoded_data, data_len);

    const size_t total = HIFS_EC_K + HIFS_EC_M;
    char **available = (char **)calloc(total, sizeof(char *));
    if (!available) return -1;
    for (size_t i = 0; i < total; ++i) available[i] = (char *)encoded_chunks[i]; /* may be NULL */

    char *decoded = NULL;
    uint64_t decoded_len = 0;

    int rc = liberasurecode_decode(g_ec.desc, available, (int)total,
                                   (uint64_t)chunk_size,
                                   /*force_metadata_checks=*/1,
                                   &decoded, &decoded_len);
    free(available);

    if (rc != 0) {
        fprintf(stderr, "partial decode failed (rc=%d)\n", rc);
        return -1;
    }

    if ((size_t)decoded_len > *data_len) {
        *data_len = (size_t)decoded_len;
        liberasurecode_decode_cleanup(g_ec.desc, decoded);
        return -2;
    }

    memcpy(decoded_data, decoded, (size_t)decoded_len);
    *data_len = (size_t)decoded_len;

    liberasurecode_decode_cleanup(g_ec.desc, decoded);
    return 0;
}


/* ======================= Internal helpers ======================= */

/* Decide which storage node & shard each stripe goes to */
void hifs_ec_choose_placement(uint64_t volume_id,
                              uint64_t block_no,
                              struct HifsEstripeLocations out_stripes[HIFS_EC_STRIPES])
{
	(void)volume_id;

	if (cascade_length <= 0)
		cascade_length = 1;
	if (last_node_in_cascade <= 0)
		last_node_in_cascade = 1;

	memset(out_stripes, 0, sizeof(struct HifsEstripeLocations) * HIFS_EC_STRIPES);

	for (size_t i = 0; i < HIFS_EC_STRIPES; ++i) {
		uint32_t node = (uint32_t)(((last_node_in_cascade - 1 + (int)i) % cascade_length) + 1);
		out_stripes[i].storage_node_id = node;
		out_stripes[i].shard_id = (uint32_t)((block_no + i) % HIFS_SHARDS_PER_NODE);
		out_stripes[i].estripe_id = hifs_alloc_estripe_id();
		out_stripes[i].block_offset = 0;
	}

	NEXT_STRIPE_NODE(last_node_in_cascade, cascade_length);
}

void hifs_compute_stripe_id(uint64_t volume_id,
			    uint64_t block_no,
			    uint32_t placement_epoch,
			    uint8_t out[HIFS_STRIPE_ID_SIZE])
{
	static const char tag[] = "STRIPE";
	const char layout[] = HIFS_STRIPE_LAYOUT_VERSION;
	EVP_MD_CTX *ctx = NULL;
	uint64_t volume_le = htole64(volume_id);
	uint64_t block_le = htole64(block_no);
	uint32_t epoch_le = htole32(placement_epoch);
	uint8_t digest[SHA256_DIGEST_LENGTH];
	unsigned int digest_len = 0;

	ctx = EVP_MD_CTX_new();
	if (!ctx) {
		memset(out, 0, HIFS_STRIPE_ID_SIZE);
		return;
	}

	if (EVP_DigestInit_ex(ctx, EVP_sha256(), NULL) != 1 ||
	    EVP_DigestUpdate(ctx, tag, sizeof(tag) - 1) != 1 ||
	    EVP_DigestUpdate(ctx, layout, sizeof(layout) - 1) != 1 ||
	    EVP_DigestUpdate(ctx, &volume_le, sizeof(volume_le)) != 1 ||
	    EVP_DigestUpdate(ctx, &block_le, sizeof(block_le)) != 1 ||
	    EVP_DigestUpdate(ctx, &epoch_le, sizeof(epoch_le)) != 1 ||
	    EVP_DigestFinal_ex(ctx, digest, &digest_len) != 1 ||
	    digest_len < HIFS_STRIPE_ID_SIZE) {
		EVP_MD_CTX_free(ctx);
		memset(out, 0, HIFS_STRIPE_ID_SIZE);
		return;
	}

	EVP_MD_CTX_free(ctx);
	memcpy(out, digest, HIFS_STRIPE_ID_SIZE);
}


bool hifs_volume_block_ec_encode(const uint8_t *buf, uint32_t len,
				 enum hifs_hash_algorithm algo,
				 const uint8_t *pre_hash,
				 struct hifs_ec_stripe_set *out)
{
#if HIFS_DEBUG_DISABLE_EC
	(void)pre_hash;
	return hifs_ec_build_plain_stripes(buf, len, algo, out);
#else
	const size_t total = HIFS_EC_K + HIFS_EC_M;
	uint8_t *encoded_chunks[HIFS_EC_K + HIFS_EC_M] = {0};
	size_t frag_size = 0;

	if (!buf || !out || len == 0 || len > HIFS_DEFAULT_BLOCK_SIZE)
		return false;

	memset(out, 0, sizeof(*out));

	if (hifs_ec_ensure_init() != 0 &&
	    hicomm_erasure_coding_init() != 0) {
		hifs_warning("EC init failed in encode");
		return false;
	}

	if (g_ec_disabled || g_ec_fallback)
		return hifs_ec_build_plain_stripes(buf, len, algo, out);

	if (hicomm_erasure_coding_encode(buf, len, encoded_chunks,
					 &frag_size, HIFS_EC_K, HIFS_EC_M) != 0) {
		hifs_warning("EC encode failed");
		for (size_t i = 0; i < total; ++i)
			free(encoded_chunks[i]);
		return hifs_ec_build_plain_stripes(buf, len, algo, out);
	}

	out->chunks = calloc(total, sizeof(uint8_t *));
	if (!out->chunks)
		goto fail;

	for (size_t i = 0; i < total; ++i) {
		out->chunks[i] = encoded_chunks[i];
		encoded_chunks[i] = NULL;
	}
	out->chunk_count = total;
	out->chunk_len = frag_size;
	out->hash_algo = algo;
	if (pre_hash) {
		memcpy(out->hash, pre_hash, sizeof(out->hash));
	} else {
		if (algo != HIFS_HASH_ALGO_SHA256) {
			hifs_warning("Unsupported hash algorithm %u without pre-hash",
				     (unsigned)algo);
			goto fail;
		}
		unsigned char digest[HIFS_BLOCK_HASH_SIZE];
		if (!hifs_sha256_digest_bytes(buf, len, digest)) {
			hifs_warning("SHA-256 digest failed");
			goto fail;
		}
		memcpy(out->hash, digest, sizeof(out->hash));
	}

	return true;

fail:
	for (size_t i = 0; i < total; ++i) {
		free(encoded_chunks[i]);
	}
	free(out->chunks);
	memset(out, 0, sizeof(*out));
	return false;
#endif
}

void hifs_volume_block_ec_free(struct hifs_ec_stripe_set *ec)
{
	if (!ec)
		return;
	if (ec->chunks) {
		for (size_t i = 0; i < ec->chunk_count; ++i)
			free(ec->chunks[i]);
		free(ec->chunks);
	}
	memset(ec, 0, sizeof(*ec));
}

static int hifs_submit_existing_block(uint64_t volume_id, uint64_t block_no,
				      enum hifs_hash_algorithm algo,
				      const uint8_t hash[HIFS_BLOCK_HASH_SIZE],
				      const struct H2SEntry *entry)
{
	struct RaftPutBlock cmd = {0};
	size_t i;

	if (!entry)
		return -EINVAL;

	cmd.hash_algo = (uint8_t)algo;
	cmd.volume_id = volume_id;
	cmd.block_no = block_no;
	memcpy(cmd.hash, hash, HIFS_BLOCK_HASH_SIZE);

	for (i = 0; i < HIFS_EC_STRIPES; ++i) {
		uint64_t estripe = entry->estripe_ids[i];
		struct EstripeLoc loc;

		if (!estripe)
			return -ENOENT;
		if (hg_kv_get_estripe_loc(estripe, &loc) != 0)
			return -ENOENT;

		cmd.ec_stripes[i].estripe_id = estripe;
		cmd.ec_stripes[i].storage_node_id = loc.storage_node_id;
		cmd.ec_stripes[i].shard_id = loc.shard_id;
		cmd.ec_stripes[i].block_offset = loc.block_offset;
	}

	return hifs_raft_submit_put_block(&cmd);
}

bool hifs_volume_block_store(uint64_t volume_id, uint64_t block_no,
			     const uint8_t *buf, uint32_t len,
			     enum hifs_hash_algorithm algo,
			     const uint8_t hash[HIFS_BLOCK_HASH_SIZE])
{
	struct hifs_ec_stripe_set ec = {0};
	bool ok = false;
	struct H2SEntry existing = {0};

	if (!buf || len == 0)
		return false;

	if (hash) {
		uint8_t hash_full[32] = {0};
		memcpy(hash_full, hash, HIFS_BLOCK_HASH_SIZE);
		if (hg_kv_get_h2s((uint8_t)algo, hash_full, &existing) == 0) {
			int rc = hifs_submit_existing_block(volume_id, block_no, algo,
							    hash, &existing);
			if (rc == 0)
				return true;
			hifs_warning("Existing hash lookup failed for vol=%llu block=%llu, forcing re-store",
				     (unsigned long long)volume_id,
				     (unsigned long long)block_no);
		}
	}
    

	if (!hifs_volume_block_ec_encode(buf, len, algo, hash, &ec))
		return false;

	ec.placement_epoch = 0;
	ec.stripe_id_algo = HIFS_STRIPE_ID_ALGO_SHA256;
	hifs_compute_stripe_id(volume_id, block_no, ec.placement_epoch,
			       (uint8_t *)ec.stripe_id);

	if (hifs_put_block_stripes(volume_id, block_no, &ec, ec.hash_algo,
				   ec.stripe_id, ec.stripe_id_algo,
				   ec.placement_epoch) == 0)
		ok = true;

	hifs_volume_block_ec_free(&ec);
	return ok;
}


int hifs_put_block(uint64_t volume_id, uint64_t block_no,
		   const void *data, size_t len,
		   enum hifs_hash_algorithm algo,
		   const uint8_t hash[HIFS_BLOCK_HASH_SIZE],
		   const uint8_t *stripe_id,
		   enum hifs_stripe_id_algorithm stripe_id_algo,
		   uint32_t placement_epoch)
{
	struct hifs_ec_stripe_set ec = {0};
	int rc;
	struct H2SEntry existing = {0};

	if (!hg_guard_local_can_write())
		return -EAGAIN;
	if (!data || len == 0 || len > HIFS_DEFAULT_BLOCK_SIZE)
		return -EINVAL;
	uint8_t derived_stripe[HIFS_STRIPE_ID_SIZE];
	if (!stripe_id || stripe_id_algo == HIFS_STRIPE_ID_ALGO_NONE) {
		hifs_compute_stripe_id(volume_id, block_no, placement_epoch,
				       derived_stripe);
		stripe_id = derived_stripe;
		stripe_id_algo = HIFS_STRIPE_ID_ALGO_SHA256;
	}

	if (hash) {
		uint8_t hash_full[32] = {0};
		memcpy(hash_full, hash, HIFS_BLOCK_HASH_SIZE);
		if (hg_kv_get_h2s((uint8_t)algo, hash_full, &existing) == 0) {
			rc = hifs_submit_existing_block(volume_id, block_no, algo,
							hash, &existing);
			if (rc == 0)
				return 0;
			hifs_warning("Existing hash lookup failed for vol=%llu block=%llu, forcing re-store",
				     (unsigned long long)volume_id,
				     (unsigned long long)block_no);
		}
	}

	if (!hifs_volume_block_ec_encode(data, (uint32_t)len, algo, hash, &ec))
		return -EIO;

	memcpy(ec.stripe_id, stripe_id, HIFS_STRIPE_ID_SIZE);
	ec.stripe_id_algo = stripe_id_algo;
	ec.placement_epoch = placement_epoch;

	rc = hifs_put_block_stripes(volume_id, block_no, &ec, algo,
				    stripe_id, stripe_id_algo, placement_epoch);
	hifs_volume_block_ec_free(&ec);
	return rc;
}

int hifs_put_block_stripes(uint64_t volume_id, uint64_t block_no,
			   const struct hifs_ec_stripe_set *ec,
			   enum hifs_hash_algorithm algo,
			   const uint8_t *stripe_id,
			   enum hifs_stripe_id_algorithm stripe_id_algo,
			   uint32_t placement_epoch)
{
	struct HifsEstripeLocations stripes[HIFS_EC_STRIPES];
	struct RaftPutBlock cmd;

	if (!ec || !ec->chunks || ec->chunk_count != HIFS_EC_STRIPES)
		return -EINVAL;
	if (!hg_guard_local_can_write())
		return -EAGAIN;

	hifs_ec_choose_placement(volume_id, block_no, stripes);

	for (size_t i = 0; i < HIFS_EC_STRIPES; ++i) {
		uint64_t offset = 0;
		int rc = hifs_send_stripe_to_node(stripes[i].storage_node_id,
						  stripes[i].shard_id,
						  stripes[i].estripe_id,
						  ec->chunks[i],
						  (uint32_t)ec->chunk_len,
						  &offset);
		if (rc != 0)
			return -EIO;
		stripes[i].block_offset = offset;
		if (hg_kv_put_estripe_chunk(stripes[i].estripe_id,
					    ec->chunks[i],
					    ec->chunk_len) != 0) {
			return -EIO;
		}
	}

	memset(&cmd, 0, sizeof(cmd));
	cmd.hash_algo = (uint8_t)algo;
	cmd.volume_id = volume_id;
	cmd.block_no = block_no;
	memcpy(cmd.hash, ec->hash, HIFS_BLOCK_HASH_SIZE);
	cmd.stripe_id_algo = (uint8_t)stripe_id_algo;
	if (stripe_id) {
		memcpy(cmd.stripe_id, stripe_id, HIFS_STRIPE_ID_SIZE);
	} else {
		memcpy(cmd.stripe_id, ec->stripe_id, HIFS_STRIPE_ID_SIZE);
	}
	cmd.placement_epoch = placement_epoch;

	for (size_t i = 0; i < HIFS_EC_STRIPES; ++i) {
		cmd.ec_stripes[i].storage_node_id = stripes[i].storage_node_id;
		cmd.ec_stripes[i].shard_id = stripes[i].shard_id;
		cmd.ec_stripes[i].estripe_id = stripes[i].estripe_id;
		cmd.ec_stripes[i].block_offset = stripes[i].block_offset;
	}

	return hifs_raft_submit_put_block(&cmd);
}

int hifs_send_stripe_to_node(uint32_t storage_node_id,
                             uint32_t shard_id,
                             uint64_t estripe_id,
                             const uint8_t *data,
                             uint32_t len,
                             uint64_t *out_block_offset)
{
    int rc = hifs_sn_tcp_send(storage_node_id, shard_id, estripe_id, data, len);
    if (rc == 0 && out_block_offset)
        *out_block_offset = 0;
    return rc;
}

uint64_t hifs_alloc_estripe_id(void)
{
    static uint64_t next_id = 1;
    return next_id++;
}
