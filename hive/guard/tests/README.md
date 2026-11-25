# Configuration tests (Stage 0, Commit 1)

```sh
make -C hive/guard test-config
SANITIZE=1 bash hive/guard/tests/run_config_tests.sh
```

The normal suite builds the full guard binary, runs C tests for the shared JSON
and bootstrap reader and immutable configuration interface, then runs 18 Python
CLI integration tests against the actual guard entry point. It checks mode
selection, precedence, production defaults, invalid membership and endpoints,
independent node paths, malformed input and startup refusal. One test creates a
real populated RocksDB under `/tmp` and verifies every database file remains
byte-for-byte unchanged after configuration checks and refused startup, including
`--initialize`. Test configuration/data directories are isolated and removed.

The sanitizer run instruments the shared reader, resolver and actual entry point
with ASan/UBSan. It links only the configuration entry-point paths using dead
section removal; unused backend services are not exercised. No Raft commits or
daemon recovery are claimed by this configuration suite. Python 3 and RocksDB's
shared library are required in addition to the build dependencies.

See [CONFIGURATION.md](../CONFIGURATION.md) for the runtime interface, safety gate
and work reserved for later commits.

# Erasure-code regression tests

From the repository root:

```sh
bash hive/guard/tests/run_erasure_code_tests.sh
SANITIZE=1 bash hive/guard/tests/run_erasure_code_tests.sh
```

Requires GCC, mysql_config, OpenSSL, RocksDB, pthreads and liberasurecode with
its built-in Reed-Solomon backend. The tests compile the production codec,
allocator, placement, endpoint parser and TCP sender. Linker wrappers substitute
the built-in Reed-Solomon backend for ISA-L and inject application allocation
failures; no production backend selection is changed. Tests run with both
values of HIFS_DEBUG_DISABLE_EC. Temporary databases and binaries are removed
when the runner exits. TCP tests use loopback listeners on ephemeral ports.

Coverage includes all recoverable fragment subsets, duplicate and corrupt
fragments, capacity errors, EC-disable transitions, missing backends, legacy
raw data, encoder allocation failures, ID allocation after reopen and abrupt
process exit, concurrent allocation, existing-data preservation, eligible-node
placement and delivery to distinct selected endpoints. ISA-L itself is not
validated by this portable suite.

# Storage compatibility

The existing SHA-256 content hash and deterministic placement ID calculation
are unchanged. Numeric estripe_id values are separate persistent fragment
handles used by RocksDB and the stripe transport. New handles combine the
stable storage-node ID in the upper 32 bits with a durably reserved counter in
the lower 32 bits. Counter allocation is serialized, synchronously written,
and checked against existing local fragment data and location keys. The node
ID must be nonzero and unique in the cluster; the allocator fails on missing
storage or counter exhaustion rather than reusing an ID. Preserve the allocator
metadata with the database and do not reuse a node identity with an empty or
rolled-back allocator database while its old fragments remain live.

Native liberasurecode fragments retain their existing format. New fallback
replicas use this header, followed by the original block bytes:

| Offset | Bytes | Field |
| --- | --- | --- |
| 0 | 8 | ASCII HIFSREP followed by version byte 1 |
| 8 | 8 | Original block length, little endian |
| 16 | 32 | SHA-256 of the original block |
| 48 | variable | Original block bytes |

The stored format selects decoding regardless of the current writer setting.
Reading EC requires its backend even if new writes use replicas. Legacy raw
replicas remain readable through hifs_volume_block_ec_decode only when their
bytes match the persisted content hash. All volume reads verify that hash.
One verified replica suffices; native EC still requires four distinct valid
fragments.

Upgrade all guard readers before enabling writes with this version: older
readers do not understand the new replica header. Existing data is not rewritten.
