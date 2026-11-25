#include "../../common/hive_common_config.h"
#include "../../common/hive_common.h"
#include "../hive_guard_config.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static char error[512];

static struct hive_config_value *parse(const char *json)
{
    struct hive_config_value *root = NULL;
    assert(hive_config_parse(json, strlen(json), &root, error, sizeof(error)) == 0);
    return root;
}

static void parser_tests(void)
{
    const char *invalid[] = {
        "", "{", "{\"a\":1,}", "[1,]", "{} garbage", "{\"a\":01}",
        "{\"a\":+1}", "{\"a\":1.}", "{\"a\":1e}", "{\"a\":truefalse}",
        "{\"a\":1,\"a\":2}", "{\"a\":1,\"\\u0061\":2}",
        "{\"a\":{\"b\":1,\"b\":2}}", "\"\\u0000\"", "\"\\ud800\"",
        "\"\\udc00\"", "\"\\ud800\\u0041\"", "\"\\q\"", "\"\xc0\xaf\"",
        "\"\xed\xa0\x80\"", "\"\xf4\x90\x80\x80\"", "\"\x80\"", "\"\xe2\x82\""
    };
    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); ++i) {
        struct hive_config_value *root = (void *)1;
        assert(hive_config_parse(invalid[i], strlen(invalid[i]), &root, error, sizeof(error)) != 0);
        assert(root == NULL);
    }
    struct hive_config_value *root = parse("{\"n\":18446744073709551615,\"s\":\"a\\n\\\"\\u263a\\ud83d\\ude00\",\"a\":[null,true,false,-1,1.5,1e2]}");
    uint64_t n;
    assert(hive_config_u64(hive_config_get(root, "n"), &n) == 0 && n == UINT64_MAX);
    assert(strcmp(hive_config_get(root, "s")->text, "a\n\"\xe2\x98\xba\xf0\x9f\x98\x80") == 0);
    for (const struct hive_config_value *v = hive_config_get(root, "a")->children; v; v = v->next)
        assert(hive_config_u64(v, &n) != 0);
    hive_config_free(root);
    const char *bad_number[] = {"", "-1", "+1", "1.0", "1e3", "1 ", " 1", "18446744073709551616"};
    for (size_t i = 0; i < sizeof(bad_number) / sizeof(bad_number[0]); ++i)
        assert(hive_config_parse_u64(bad_number[i], &n) != 0);
    assert(hive_config_parse_u64("9007199254740993", &n) == 0 && n == UINT64_C(9007199254740993));
    const char *valid = "{\"nested\":[{\"text\":\"\\u1234\"},123]}";
    for (size_t i = 0; i < strlen(valid); ++i) {
        root = NULL;
        assert(hive_config_parse(valid, i, &root, error, sizeof(error)) != 0);
        assert(!root);
    }
    char *huge = malloc(HIVE_CONFIG_MAX_BYTES + 1);
    assert(huge);
    memset(huge, ' ', HIVE_CONFIG_MAX_BYTES + 1);
    assert(hive_config_parse(huge, HIVE_CONFIG_MAX_BYTES + 1, &root, error, sizeof(error)) != 0);
    free(huge);
    char embedded[] = {'{','}',0,' '};
    assert(hive_config_parse(embedded, sizeof(embedded), &root, error, sizeof(error)) != 0);
    char deep[80];
    memset(deep, '[', 39); memset(deep + 39, ']', 39); deep[78] = 0;
    assert(hive_config_parse(deep, 78, &root, error, sizeof(error)) != 0);
    char *wide = malloc(10003);
    assert(wide);
    wide[0] = '[';
    for (size_t i = 0; i < 5000; ++i) { wide[1 + i * 2] = '0'; wide[2 + i * 2] = ','; }
    wide[10000] = ']'; wide[10001] = 0;
    assert(hive_config_parse(wide, 10001, &root, error, sizeof(error)) != 0);
    free(wide);
    puts("PASS bounded JSON, UTF-8, exact integers, duplicates and truncation");
}

static void bootstrap_tests(void)
{
    struct hive_bootstrap_config cfg = {0};
    struct hive_config_value *root = parse("{\"cluster_id\":18446744073709551615,\"node_id\":4294967295,\"storage_node_guard_port\":65535,\"job_id\":\"a\\\"b\",\"ready_4_web_conf\":\"YES\"}");
    assert(hive_config_bootstrap_apply(root, &cfg, error, sizeof(error)) == 0);
    assert(cfg.cluster_id == UINT64_MAX && cfg.storage_node_id == UINT32_MAX);
    assert(cfg.storage_node_guard_port == UINT16_MAX && cfg.ready_for_web_conf);
    assert(strcmp(cfg.job_id, "a\"b") == 0);
    hive_config_free(root);
    struct hive_bootstrap_config saved = cfg;
    const char *bad[] = {
        "{\"storage_node_id\":4294967296}", "{\"storage_node_guard_port\":65536}",
        "{\"cluster_id\":18446744073709551616}", "{\"cluster_id\":-1}",
        "{\"cluster_id\":true}", "{\"node_id\":1,\"storage_node_id\":2}",
        "{\"job_id\":1}", "{\"storage_node_fenced\":256}",
        "{\"job_id\":\"changed\",\"stage_of_config\":4294967296}",
        "{\"ready_4_web_conf\":[]}", "[]"
    };
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); ++i) {
        root = parse(bad[i]);
        assert(hive_config_bootstrap_apply(root, &cfg, error, sizeof(error)) != 0);
        assert(memcmp(&cfg, &saved, sizeof(cfg)) == 0);
        hive_config_free(root);
    }
    root = parse("{\"storage_node_id\":null,\"node_id\":null,\"ready_4_web_conf\":null}");
    assert(hive_config_bootstrap_apply(root, &cfg, error, sizeof(error)) == 0);
    assert(memcmp(&cfg, &saved, sizeof(cfg)) == 0);
    hive_config_free(root);
    puts("PASS shared bootstrap reader preserves 64-bit IDs and rejects narrowing atomically");
}

static void install_test(void)
{
    char file[] = "/tmp/hg-config-unit-XXXXXX";
    int fd = mkstemp(file);
    assert(fd >= 0 && write(fd, "{}", 2) == 2);
    close(fd);
    char option[sizeof(file) + 10];
    snprintf(option, sizeof(option), "--config=%s", file);
    char *args[] = {"test", option, "--mode=development", "--cluster-id=18446744073709551615",
        "--node-id=1", "--data-dir=/tmp/hg-config-unit-data",
        "--storage-nodes=[{\"id\":1,\"address\":\"127.0.0.1\",\"guard_port\":17070,\"stripe_port\":17071,\"capacity_bytes\":1099511627776}]",
        "--raft-members=[{\"id\":1,\"address\":\"127.0.0.1:17072\",\"role\":\"voter\"}]"};
    struct hg_runtime_config cfg;
    assert(hg_runtime_config_get() == NULL);
    assert(hg_runtime_config_resolve(sizeof(args) / sizeof(args[0]), args, &cfg, error, sizeof(error)) == 0);
    assert(cfg.cluster_id == UINT64_MAX && cfg.listen_port == 17070);
    assert(hg_runtime_config_install(&cfg) == 0);
    cfg.cluster_id = 12;
    assert(hg_runtime_config_get()->cluster_id == UINT64_MAX);
    assert(hg_runtime_config_install(&cfg) != 0);
    unlink(file);
    puts("PASS validated configuration is installed once and copied immutably");
}

int main(void)
{
    parser_tests();
    bootstrap_tests();
    install_test();
    return 0;
}
