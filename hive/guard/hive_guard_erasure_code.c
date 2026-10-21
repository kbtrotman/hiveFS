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
#include <pthread.h>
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
#include "hive_guard_placement.h"

/* Serialize descriptor initialization, use, and destruction. */
static pthread_mutex_t g_ec_lock = PTHREAD_MUTEX_INITIALIZER;
static int g_ec_desc = -1;
static bool g_ec_warning_emitted;

/* Raw replicas have their own versioned wire format. Native EC fragments
 * already carry liberasurecode metadata. Never infer the read format from
 * the current writer's debug flags or backend availability. */
static const uint8_t replica_magic[8] = {'H', 'I', 'F', 'S', 'R', 'E', 'P', 1};
#define HIFS_REPLICA_HEADER_SIZE (16u + SHA256_DIGEST_LENGTH)

static bool hifs_sha256_digest_bytes(const void *buf, size_t len,
                                     uint8_t out[SHA256_DIGEST_LENGTH])
{
    unsigned int digest_len = 0;
    return out && EVP_Digest(buf, len, out, &digest_len,
                             EVP_sha256(), NULL) == 1 &&
           digest_len == SHA256_DIGEST_LENGTH;
}

static bool hifs_ec_disabled(void)
{
    const char *env = getenv("HIVE_GUARD_DISABLE_EC");
    return HIFS_DEBUG_DISABLE_EC ||
           (env && (*env == '1' || *env == 'y' || *env == 'Y' ||
                    *env == 't' || *env == 'T'));
}

/* Caller holds g_ec_lock. Reads may need EC even when new writes use replicas. */
static int hifs_ec_init_locked(void)
{
    if (g_ec_desc > 0)
        return 0;
    struct ec_args args = {0};
    args.k = HIFS_EC_K;
    args.m = HIFS_EC_M;
    args.w = HIFS_EC_W;
    args.hd = HIFS_EC_M;
    args.ct = HIFS_EC_CHECKSUM;
    if (liberasurecode_backend_available(EC_BACKEND_ISA_L_RS_VAND))
        g_ec_desc = liberasurecode_instance_create(EC_BACKEND_ISA_L_RS_VAND, &args);
    if (g_ec_desc <= 0) {
        if (!g_ec_warning_emitted) {
            fprintf(stderr, "hivefs: ISA-L backend unavailable; EC reads cannot proceed\n");
            g_ec_warning_emitted = true;
        }
        return -1;
    }
    return 0;
}

int hifs_ec_ensure_init(void)
{
    /* The writer can use tagged replicas when the backend is unavailable. */
    pthread_mutex_lock(&g_ec_lock);
    if (!hifs_ec_disabled())
        (void)hifs_ec_init_locked();
    pthread_mutex_unlock(&g_ec_lock);
    return 0;
}

int hicomm_erasure_coding_init(void)
{
    return hifs_ec_ensure_init();
}

int hicomm_erasure_coding_cleanup(void)
{
    pthread_mutex_lock(&g_ec_lock);
    if (g_ec_desc > 0)
        liberasurecode_instance_destroy(g_ec_desc);
    g_ec_desc = -1;
    g_ec_warning_emitted = false;
    pthread_mutex_unlock(&g_ec_lock);
    return 0;
}

static int fallback_encode(const uint8_t *data, size_t data_len,
                           uint8_t **encoded_chunks, size_t *chunk_size)
{
    uint8_t digest[SHA256_DIGEST_LENGTH];
    uint64_t length_le = htole64(data_len);
    size_t size = HIFS_REPLICA_HEADER_SIZE + data_len;
    if (!hifs_sha256_digest_bytes(data, data_len, digest))
        return -1;
    for (size_t i = 0; i < HIFS_EC_STRIPES; ++i) {
        encoded_chunks[i] = malloc(size);
        if (!encoded_chunks[i]) {
            for (size_t j = 0; j < i; ++j) {
                free(encoded_chunks[j]);
                encoded_chunks[j] = NULL;
            }
            return -1;
        }
        memcpy(encoded_chunks[i], replica_magic, sizeof(replica_magic));
        memcpy(encoded_chunks[i] + 8, &length_le, sizeof(length_le));
        memcpy(encoded_chunks[i] + 16, digest, sizeof(digest));
        memcpy(encoded_chunks[i] + HIFS_REPLICA_HEADER_SIZE, data, data_len);
    }
    *chunk_size = size;
    return 0;
}

static int hifs_ec_copy_result(const uint8_t *src, size_t len,
                               uint8_t *out, size_t *out_len)
{
    if (*out_len < len) {
        *out_len = len;
        return -2;
    }
    memcpy(out, src, len);
    *out_len = len;
    return 0;
}

/* Caller supplies k+m empty slots and frees the allocated fragments. */
int hicomm_erasure_coding_encode(const uint8_t *data, size_t data_len,
                                 uint8_t **encoded_chunks, size_t *chunk_size,
                                 size_t num_data_chunks, size_t num_parity_chunks)
{
    if (!data || !data_len || data_len > HIFS_DEFAULT_BLOCK_SIZE ||
        !encoded_chunks || !chunk_size || num_data_chunks != HIFS_EC_K ||
        num_parity_chunks != HIFS_EC_M)
        return -1;
    memset(encoded_chunks, 0, HIFS_EC_STRIPES * sizeof(*encoded_chunks));
    *chunk_size = 0;
    pthread_mutex_lock(&g_ec_lock);
    if (hifs_ec_disabled() || hifs_ec_init_locked() != 0) {
        pthread_mutex_unlock(&g_ec_lock);
        return fallback_encode(data, data_len, encoded_chunks, chunk_size);
    }

    char **data_frags = NULL, **parity_frags = NULL;
    uint64_t frag_len = 0;
    int rc = liberasurecode_encode(g_ec_desc, (const char *)data, data_len,
                                   &data_frags, &parity_frags, &frag_len);
    if (rc != 0) {
        pthread_mutex_unlock(&g_ec_lock);
        return -1;
    }
    for (size_t i = 0; i < HIFS_EC_STRIPES; ++i) {
        const char *src = i < HIFS_EC_K ? data_frags[i] : parity_frags[i - HIFS_EC_K];
        encoded_chunks[i] = malloc(frag_len);
        if (!encoded_chunks[i]) {
            rc = -1;
            break;
        }
        memcpy(encoded_chunks[i], src, frag_len);
    }
    liberasurecode_encode_cleanup(g_ec_desc, data_frags, parity_frags);
    pthread_mutex_unlock(&g_ec_lock);
    if (rc != 0) {
        for (size_t i = 0; i < HIFS_EC_STRIPES; ++i) {
            free(encoded_chunks[i]);
            encoded_chunks[i] = NULL;
        }
        return -1;
    }
    *chunk_size = frag_len;
    return 0;
}

/* Both entry points accept sparse arrays. Fragment indices live in the
 * library headers; NULL placeholders must never be passed to the decoder. */
int hicomm_erasure_coding_decode(uint8_t **encoded_chunks, size_t chunk_size,
                                 size_t num_data_chunks, size_t num_parity_chunks,
                                 uint8_t *decoded_data, size_t *data_len)
{
    if (!encoded_chunks || !decoded_data || !data_len || !chunk_size ||
        num_data_chunks != HIFS_EC_K || num_parity_chunks != HIFS_EC_M)
        return -1;

    for (size_t i = 0; i < HIFS_EC_STRIPES; ++i) {
        const uint8_t *chunk = encoded_chunks[i];
        if (!chunk || chunk_size < HIFS_REPLICA_HEADER_SIZE ||
            memcmp(chunk, replica_magic, sizeof(replica_magic)) != 0)
            continue;
        uint64_t length_le;
        uint8_t digest[SHA256_DIGEST_LENGTH];
        memcpy(&length_le, chunk + 8, sizeof(length_le));
        size_t len = chunk_size - HIFS_REPLICA_HEADER_SIZE;
        const uint8_t *data = chunk + HIFS_REPLICA_HEADER_SIZE;
        if (!len || len > HIFS_DEFAULT_BLOCK_SIZE || le64toh(length_le) != len ||
            !hifs_sha256_digest_bytes(data, len, digest) ||
            memcmp(digest, chunk + 16, sizeof(digest)) != 0)
            continue;
        return hifs_ec_copy_result(data, len, decoded_data, data_len);
    }

    if (chunk_size < sizeof(fragment_header_t))
        return -1;
    pthread_mutex_lock(&g_ec_lock);
    if (hifs_ec_init_locked() != 0) {
        pthread_mutex_unlock(&g_ec_lock);
        return -1;
    }
    char *available[HIFS_EC_STRIPES];
    bool seen[HIFS_EC_STRIPES] = {false};
    int count = 0;
    for (size_t i = 0; i < HIFS_EC_STRIPES; ++i) {
        if (!encoded_chunks[i])
            continue;
        fragment_header_t hdr;
        memcpy(&hdr, encoded_chunks[i], sizeof(hdr));
        /* Bound the lengths before library checksum validation reads payload. */
        if (hdr.magic != LIBERASURECODE_FRAG_HEADER_MAGIC ||
            hdr.meta.idx >= HIFS_EC_STRIPES || seen[hdr.meta.idx] ||
            (uint64_t)hdr.meta.size + hdr.meta.frag_backend_metadata_size !=
                chunk_size - sizeof(hdr) ||
            !hdr.meta.orig_data_size || hdr.meta.orig_data_size > HIFS_DEFAULT_BLOCK_SIZE ||
            is_invalid_fragment(g_ec_desc, (char *)encoded_chunks[i]))
            continue;
        available[count++] = (char *)encoded_chunks[i];
        seen[hdr.meta.idx] = true;
    }
    char *decoded = NULL;
    uint64_t decoded_len = 0;
    int rc = -1;
    if (count >= HIFS_EC_K) {
        rc = liberasurecode_decode(g_ec_desc, available, count, chunk_size,
                                   1, &decoded, &decoded_len);
        if (rc == 0) {
            if (decoded_len > HIFS_DEFAULT_BLOCK_SIZE)
                rc = -1;
            else
                rc = hifs_ec_copy_result((uint8_t *)decoded, decoded_len,
                                         decoded_data, data_len);
        }
    }
    if (decoded)
        liberasurecode_decode_cleanup(g_ec_desc, decoded);
    pthread_mutex_unlock(&g_ec_lock);
    return rc == 0 || rc == -2 ? rc : -1;
}

int hicomm_erasure_coding_rebuild_from_partial(uint8_t **encoded_chunks, size_t chunk_size,
                                               size_t num_data_chunks, size_t num_parity_chunks,
                                               uint8_t *decoded_data, size_t *data_len)
{
    return hicomm_erasure_coding_decode(encoded_chunks, chunk_size,
                                         num_data_chunks, num_parity_chunks,
                                         decoded_data, data_len);
}

/* Legacy raw replicas have no header. Recognize them only by the persisted
 * content hash, then verify decoded data as well. Unknown bytes are not raw. */
int hifs_volume_block_ec_decode(uint8_t **chunks, size_t chunk_size,
                                enum hifs_hash_algorithm algo,
                                const uint8_t hash[HIFS_BLOCK_HASH_SIZE],
                                uint8_t *out, size_t *out_len)
{
    uint8_t digest[SHA256_DIGEST_LENGTH];
    if (!chunks || !hash || !out || !out_len || algo != HIFS_HASH_ALGO_SHA256)
        return -1;
    if (chunk_size && chunk_size <= HIFS_DEFAULT_BLOCK_SIZE) {
        for (size_t i = 0; i < HIFS_EC_STRIPES; ++i) {
            if (chunks[i] && hifs_sha256_digest_bytes(chunks[i], chunk_size, digest) &&
                memcmp(digest, hash, sizeof(digest)) == 0)
                return hifs_ec_copy_result(chunks[i], chunk_size, out, out_len);
        }
    }
    int rc = hicomm_erasure_coding_decode(chunks, chunk_size, HIFS_EC_K, HIFS_EC_M,
                                          out, out_len);
    if (rc == 0 && (!hifs_sha256_digest_bytes(out, *out_len, digest) ||
                    memcmp(digest, hash, sizeof(digest)) != 0))
        return -1;
    return rc;
}

/* Decide which storage node & shard each stripe goes to */
int hifs_ec_choose_placement(uint64_t volume_id, uint64_t block_no,
                              uint32_t placement_epoch,
                              struct HifsEstripeLocations out_stripes[HIFS_EC_STRIPES])
{
    if (!out_stripes)
        return -EINVAL;
    memset(out_stripes, 0, sizeof(*out_stripes) * HIFS_EC_STRIPES);
    struct hifs_placement_seed seed = {
        .cluster_id = hbc.cluster_id,
        .fs_id = volume_id,
        .lba_start = block_no,
        .block_count = 1,
        .placement_epoch = placement_epoch,
    };
    struct hifs_placement_result placement = {0};
    int rc = hifs_place_stripe(&seed, &placement);
    if (rc != 0)
        return rc;
    if (placement.target_count != HIFS_EC_STRIPES)
        return -EINVAL;
    bool seen[HIFS_EC_STRIPES] = {false};
    for (size_t i = 0; i < placement.target_count; ++i) {
        uint32_t idx = placement.targets[i].frag_idx;
        if (idx >= HIFS_EC_STRIPES || seen[idx] || !placement.targets[i].node_id)
            return -EINVAL;
        seen[idx] = true;
        out_stripes[idx].storage_node_id = placement.targets[i].node_id;
        out_stripes[idx].shard_id = (uint32_t)((block_no + idx) % HIFS_SHARDS_PER_NODE);
        out_stripes[idx].estripe_id = hifs_alloc_estripe_id();
        if (!out_stripes[idx].estripe_id)
            return -EIO;
    }
    return 0;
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
    if (!out)
        return false;
    memset(out, 0, sizeof(*out));
    if (!buf || !len || len > HIFS_DEFAULT_BLOCK_SIZE || algo != HIFS_HASH_ALGO_SHA256)
        return false;
    out->hash_algo = algo;
    if (pre_hash)
        memcpy(out->hash, pre_hash, sizeof(out->hash));
    else if (!hifs_sha256_digest_bytes(buf, len, out->hash))
        goto fail;
    out->chunk_count = HIFS_EC_STRIPES;
    out->chunks = calloc(out->chunk_count, sizeof(*out->chunks));
    if (!out->chunks ||
        hicomm_erasure_coding_encode(buf, len, out->chunks, &out->chunk_len,
                                     HIFS_EC_K, HIFS_EC_M) != 0)
        goto fail;
    return true;
fail:
    hifs_volume_block_ec_free(out);
    return false;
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

	int placement_rc = hifs_ec_choose_placement(volume_id, block_no,
                                                       placement_epoch, stripes);
	if (placement_rc != 0)
		return placement_rc;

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
    uint64_t id = 0;
    if (hg_kv_alloc_estripe_id(storage_node_id, &id) != 0)
        return 0;
    return id;
}
