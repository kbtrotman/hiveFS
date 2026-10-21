/* Integration regressions: real codec, RocksDB, placement and TCP transport.
 * Only cluster discovery and ISA-L selection are substituted for this test. */
#include <assert.h>
#include <errno.h>
#include <limits.h>
#include <pthread.h>
#include <poll.h>
#include <sys/wait.h>
#include <arpa/inet.h>
#include <openssl/sha.h>
#include "hive_guard.h"
#include "hive_guard_erasure_code.h"
#include "hive_guard_kv.h"
#include "hive_guard_sql.h"
#include "hive_guard_sn_tcp.h"

unsigned int storage_node_id = 7;
struct hive_bootstrap_config hbc;
static struct hive_storage_node nodes[8];
static size_t node_count;
static bool backend_missing;
static int fail_allocation = -1;

void *__real_malloc(size_t);
void *__real_calloc(size_t, size_t);
void *__wrap_malloc(size_t n)
{
    if (fail_allocation >= 0 && fail_allocation-- == 0)
        return NULL;
    return __real_malloc(n);
}
void *__wrap_calloc(size_t n, size_t size)
{
    if (fail_allocation >= 0 && fail_allocation-- == 0)
        return NULL;
    return __real_calloc(n, size);
}
int __real_liberasurecode_backend_available(ec_backend_id_t);
int __real_liberasurecode_instance_create(ec_backend_id_t, struct ec_args *);
int __wrap_liberasurecode_backend_available(ec_backend_id_t id)
{
    assert(id == EC_BACKEND_ISA_L_RS_VAND);
    return !backend_missing &&
        __real_liberasurecode_backend_available(EC_BACKEND_LIBERASURECODE_RS_VAND);
}
int __wrap_liberasurecode_instance_create(ec_backend_id_t id, struct ec_args *args)
{
    assert(id == EC_BACKEND_ISA_L_RS_VAND);
    struct ec_args portable = *args;
    portable.w = 8;
    return __real_liberasurecode_instance_create(EC_BACKEND_LIBERASURECODE_RS_VAND,
                                                &portable);
}
const struct hive_storage_node *hifs_get_storage_nodes(size_t *count)
{
    *count = node_count;
    return nodes;
}
bool hifs_load_storage_nodes(void) { return false; }

static void assert_read(struct hifs_ec_stripe_set *ec, const uint8_t *input,
                         size_t len, unsigned mask)
{
    uint8_t *chunks[HIFS_EC_STRIPES] = {0};
    uint8_t output[HIFS_DEFAULT_BLOCK_SIZE];
    for (size_t i = 0; i < HIFS_EC_STRIPES; ++i)
        if (mask & (1u << i))
            chunks[i] = ec->chunks[i];
    size_t out_len = sizeof(output);
    assert(hifs_volume_block_ec_decode(chunks, ec->chunk_len, ec->hash_algo,
                                       ec->hash, output, &out_len) == 0);
    assert(out_len == len && !memcmp(input, output, len));
}

static void test_codec(void)
{
    uint8_t input[HIFS_DEFAULT_BLOCK_SIZE], output[HIFS_DEFAULT_BLOCK_SIZE];
    for (size_t i = 0; i < sizeof(input); ++i)
        input[i] = (uint8_t)(i * 37 + i / 11);
    struct hifs_ec_stripe_set ec = {0};
    unsetenv("HIVE_GUARD_DISABLE_EC");
    assert(hifs_volume_block_ec_encode(input, sizeof(input), HIFS_HASH_ALGO_SHA256,
                                       NULL, &ec));
#if !HIFS_DEBUG_DISABLE_EC
    /* Every combination of four, five or six native fragments must recover. */
    for (unsigned mask = 0; mask < (1u << HIFS_EC_STRIPES); ++mask)
        if (__builtin_popcount(mask) >= HIFS_EC_K)
            assert_read(&ec, input, sizeof(input), mask);
    uint8_t *sparse[HIFS_EC_STRIPES] = {ec.chunks[0], ec.chunks[1], ec.chunks[2]};
    size_t len = sizeof(output);
    assert(hicomm_erasure_coding_rebuild_from_partial(sparse, ec.chunk_len,
            HIFS_EC_K, HIFS_EC_M, output, &len) == -1);
    sparse[3] = ec.chunks[2]; /* A duplicate is not an additional fragment. */
    assert(hicomm_erasure_coding_decode(sparse, ec.chunk_len,
            HIFS_EC_K, HIFS_EC_M, output, &len) == -1);
    len = 1;
    assert(hicomm_erasure_coding_decode(ec.chunks, ec.chunk_len,
            HIFS_EC_K, HIFS_EC_M, output, &len) == -2);
    assert(len == sizeof(input));
    len = sizeof(output);
    assert(hicomm_erasure_coding_decode(ec.chunks, sizeof(fragment_header_t) - 1,
            HIFS_EC_K, HIFS_EC_M, output, &len) == -1);
    ec.chunks[0][sizeof(fragment_header_t)] ^= 1;
    assert_read(&ec, input, sizeof(input), 63); /* Discard corrupt data, use parity. */
    ec.chunks[0][sizeof(fragment_header_t)] ^= 1;

    hicomm_erasure_coding_cleanup();
    setenv("HIVE_GUARD_DISABLE_EC", "1", 1);
    assert_read(&ec, input, sizeof(input), 63); /* Disable applies to writes only. */
    hicomm_erasure_coding_cleanup();
    backend_missing = true;
    len = sizeof(output);
    assert(hifs_volume_block_ec_decode(ec.chunks, ec.chunk_len, ec.hash_algo,
                                       ec.hash, output, &len) == -1);
    backend_missing = false;
#endif
    hifs_volume_block_ec_free(&ec);

    /* Write raw replicas, then switch back to EC before reading. */
    setenv("HIVE_GUARD_DISABLE_EC", "1", 1);
    assert(hifs_volume_block_ec_encode(input, sizeof(input), HIFS_HASH_ALGO_SHA256,
                                       NULL, &ec));
    assert(ec.chunk_len > sizeof(input));
    hicomm_erasure_coding_cleanup();
    unsetenv("HIVE_GUARD_DISABLE_EC");
    backend_missing = true; /* Tagged replicas need no backend. */
    for (unsigned i = 0; i < HIFS_EC_STRIPES; ++i)
        assert_read(&ec, input, sizeof(input), 1u << i);
    ec.chunks[0][ec.chunk_len - 1] ^= 1;
    assert_read(&ec, input, sizeof(input), 63);
    uint8_t *bad[HIFS_EC_STRIPES] = {ec.chunks[0]};
    size_t out_len = sizeof(output);
    assert(hifs_volume_block_ec_decode(bad, ec.chunk_len, ec.hash_algo,
                                       ec.hash, output, &out_len) == -1);
    out_len = 1;
    assert(hifs_volume_block_ec_decode(ec.chunks, ec.chunk_len, ec.hash_algo,
                                       ec.hash, output, &out_len) == -2);
    assert(out_len == sizeof(input));
    backend_missing = false;
    hifs_volume_block_ec_free(&ec);

    /* An unavailable backend writes recognizable replicas, including small blocks. */
    hicomm_erasure_coding_cleanup();
    backend_missing = true;
    assert(hifs_volume_block_ec_encode(input, 1, HIFS_HASH_ALGO_SHA256, NULL, &ec));
    backend_missing = false;
    assert_read(&ec, input, 1, 32);
    hifs_volume_block_ec_free(&ec);

    /* Old untagged data is accepted only with a matching persisted hash,
     * even when its bytes happen to begin with the new replica marker. */
    memcpy(input, "HIFSREP\1", 8);
    uint8_t hash[SHA256_DIGEST_LENGTH];
    SHA256(input, sizeof(input), hash);
    uint8_t *legacy[HIFS_EC_STRIPES] = {NULL, NULL, NULL, NULL, NULL, input};
    out_len = sizeof(output);
    assert(hifs_volume_block_ec_decode(legacy, sizeof(input), HIFS_HASH_ALGO_SHA256,
                                       hash, output, &out_len) == 0);
    assert(!memcmp(input, output, sizeof(input)));
    hash[0] ^= 1;
    out_len = sizeof(output);
    assert(hifs_volume_block_ec_decode(legacy, sizeof(input), HIFS_HASH_ALGO_SHA256,
                                       hash, output, &out_len) == -1);

    /* Inject every allocation failure in native and replica encoders; ASan/LSan
     * checks that ownership is released. A failed result must be freeable. */
    for (int disabled = 0; disabled <= 1; ++disabled) {
        setenv("HIVE_GUARD_DISABLE_EC", disabled ? "1" : "0", 1);
        for (int allocation = 0; allocation < HIFS_EC_STRIPES + 2; ++allocation) {
            fail_allocation = allocation;
            bool ok = hifs_volume_block_ec_encode(input, sizeof(input),
                                                   HIFS_HASH_ALGO_SHA256, NULL, &ec);
            fail_allocation = -1;
            if (!ok)
                assert(!ec.chunks && !ec.chunk_count);
            hifs_volume_block_ec_free(&ec);
        }
    }
    assert(!hifs_volume_block_ec_encode(input, sizeof(input), HIFS_HASH_ALGO_NONE,
                                        NULL, &ec));
    assert(!ec.chunks);
    unsetenv("HIVE_GUARD_DISABLE_EC");
    hicomm_erasure_coding_cleanup();
    puts("codec: partial recovery, format transitions, corruption, legacy data and allocation failures passed");
}

static void *allocate_ids(void *arg)
{
    uint64_t *ids = arg;
    for (int i = 0; i < 32; ++i)
        assert(hg_kv_alloc_estripe_id(7, &ids[i]) == 0);
    return NULL;
}

static void test_ids(const char *path)
{
    uint64_t first, next, other;
    assert(hg_kv_alloc_estripe_id(7, &first) < 0); /* DB unavailable. */
    assert(hg_kv_init(path) == 0);
    uint64_t existing = ((uint64_t)7 << 32) | 1;
    assert(hg_kv_put_estripe_chunk(existing, (const uint8_t *)"old", 3) == 0);
    assert(hg_kv_alloc_estripe_id(7, &first) == 0 && first > existing);
    hg_kv_shutdown();
    assert(hg_kv_init(path) == 0);
    assert(hg_kv_alloc_estripe_id(7, &next) == 0 && next > first);
    assert(hg_kv_alloc_estripe_id(42, &other) == 0 && other != next);
    assert(hg_kv_alloc_estripe_id(0, &other) == -EINVAL);
    uint8_t *old; size_t old_len;
    assert(hg_kv_get_estripe_chunk(existing, &old, &old_len) == 0);
    assert(old_len == 3 && !memcmp(old, "old", 3));
    free(old);
    pthread_t threads[4];
    uint64_t ids[4][32];
    for (int i = 0; i < 4; ++i)
        assert(!pthread_create(&threads[i], NULL, allocate_ids, ids[i]));
    for (int i = 0; i < 4; ++i)
        pthread_join(threads[i], NULL);
    uint64_t max = 0;
    for (size_t i = 0; i < 128; ++i) {
        uint64_t id = ids[i / 32][i % 32];
        assert(id > next);
        if (id > max) max = id;
        for (size_t j = i + 1; j < 128; ++j)
            assert(id != ids[j / 32][j % 32]);
    }
    hg_kv_shutdown();
    /* Simulate exit after reserving an ID, before any fragment was written. */
    pid_t child = fork();
    assert(child >= 0);
    if (!child) {
        assert(!hg_kv_init(path));
        assert(!hg_kv_alloc_estripe_id(7, &next) && next > max);
        _exit(0);
    }
    int status;
    assert(waitpid(child, &status, 0) == child && WIFEXITED(status) && !WEXITSTATUS(status));
    assert(!hg_kv_init(path));
    assert(!hg_kv_alloc_estripe_id(7, &next) && next > max + 1);
    puts("IDs: existing-data preservation, reopen, concurrent allocation and process exit passed");
}

static void test_placement(void)
{
    const uint32_t ids[] = {7, 42, 120, 500, 501, 900, 2, 3};
    node_count = 8;
    for (size_t i = 0; i < node_count; ++i) {
        nodes[i].id = ids[i];
        nodes[i].online = 1;
        nodes[i].storage_capacity_bytes = UINT64_C(1) << 30;
    }
    nodes[6].online = 0;
    nodes[7].fenced = 1;
    struct HifsEstripeLocations locs[HIFS_EC_STRIPES];
    assert(!hifs_ec_choose_placement(123, 456, 9, locs));
    for (size_t i = 0; i < HIFS_EC_STRIPES; ++i) {
        assert(locs[i].storage_node_id != 1 && locs[i].storage_node_id != 2 &&
                locs[i].storage_node_id != 3 && locs[i].estripe_id);
        for (size_t j = i + 1; j < HIFS_EC_STRIPES; ++j)
            assert(locs[i].storage_node_id != locs[j].storage_node_id);
    }
    node_count = 0;
    assert(hifs_ec_choose_placement(123, 456, 9, locs) == -ENODEV);
    node_count = 8;
    uint8_t a[HIFS_STRIPE_ID_SIZE], b[HIFS_STRIPE_ID_SIZE];
    hifs_compute_stripe_id(123, 456, 9, a);
    hifs_compute_stripe_id(123, 456, 9, b);
    assert(!memcmp(a, b, sizeof(a)));
    hifs_compute_stripe_id(123, 456, 10, b);
    assert(memcmp(a, b, sizeof(a)));
    puts("placement: distinct eligible node IDs, missing membership and deterministic IDs passed");
}

static int make_listener(uint16_t *port)
{
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    assert(fd >= 0);
    struct sockaddr_in addr = {.sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    assert(!bind(fd, (struct sockaddr *)&addr, sizeof(addr)));
    socklen_t len = sizeof(addr);
    assert(!getsockname(fd, (struct sockaddr *)&addr, &len));
    *port = ntohs(addr.sin_port);
    assert(!listen(fd, 4));
    return fd;
}

static void test_transport(void)
{
    char host[128]; uint16_t port;
    struct hive_storage_node node = {.address = "[::1]:12345"};
    assert(hifs_storage_node_endpoint(&node, host, sizeof(host), &port));
    assert(!strcmp(host, "::1") && port == 12345);
    strcpy(node.address, "2001:db8::1"); node.stripe_port = 23456;
    assert(hifs_storage_node_endpoint(&node, host, sizeof(host), &port));
    assert(!strcmp(host, "2001:db8::1") && port == 23456);
    strcpy(node.address, "localhost:70000");
    assert(!hifs_storage_node_endpoint(&node, host, sizeof(host), &port));
    unsetenv("HIFS_STRIPE_TARGET_HOST"); unsetenv("HIFS_STRIPE_TARGET_PORT");
    int listeners[2];
    node_count = 2;
    for (int i = 0; i < 2; ++i) {
        strcpy(nodes[i].address, "127.0.0.1");
        listeners[i] = make_listener(&nodes[i].stripe_port);
    }
    for (int i = 0; i < 2; ++i) {
        assert(!hifs_sn_tcp_send(nodes[i].id, 0, 123, (uint8_t *)"payload", 7));
        struct pollfd pollfd = {.fd = listeners[i], .events = POLLIN};
        assert(poll(&pollfd, 1, 1000) == 1);
        int client = accept(listeners[i], NULL, NULL);
        assert(client >= 0);
        uint8_t wire[27]; size_t received = 0;
        while (received < sizeof(wire)) {
            ssize_t n = read(client, wire + received, sizeof(wire) - received);
            assert(n > 0); received += (size_t)n;
        }
        uint32_t wire_node;
        memcpy(&wire_node, wire, sizeof(wire_node));
        assert(ntohl(wire_node) == nodes[i].id && !memcmp(wire + 20, "payload", 7));
        close(client);
    }
    assert(hifs_sn_tcp_send(9999, 0, 123, (uint8_t *)"payload", 7) < 0);
    close(listeners[0]); close(listeners[1]);
    puts("transport: endpoint parsing and delivery to distinct selected nodes passed");
}

int main(int argc, char **argv)
{
    assert(argc == 2);
    assert(__real_liberasurecode_backend_available(EC_BACKEND_LIBERASURECODE_RS_VAND));
    test_codec();
    test_ids(argv[1]);
    test_placement();
    test_transport();
    hg_kv_shutdown();
    return 0;
}
