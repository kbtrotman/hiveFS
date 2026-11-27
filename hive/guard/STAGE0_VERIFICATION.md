# Stage 0 acceptance verification

Run from the repository root:

```sh
make -C hive/guard test-stage0
SANITIZE=1 make -C hive/guard test-stage0
```

The same entry point supports explicit retained evidence and targeted diagnosis:

```sh
python3 hive/guard/tests/run_stage0_tests.py --list
python3 hive/guard/tests/run_stage0_tests.py --output-dir=/tmp/hivefs-stage0-normal
python3 hive/guard/tests/run_stage0_tests.py --sanitize --output-dir=/tmp/hivefs-stage0-sanitized
python3 hive/guard/tests/run_stage0_tests.py --suite stage0-safeguards
```

Output directories must be new; evidence is never overwritten. Default output is a
private /tmp directory. Run one acceptance job per checkout: normal guard objects
are rebuilt once with make -B (including all headers); test runners then link their
own temporary real guards/fault variants. Do not run these commands against deployed
stores. Every integration fixture uses isolated temporary directories and ephemeral
loopback endpoints. No normal client tools or kernel modules are built or modified.

## Suites and accounting

The consolidated runner delegates to existing test scripts, once per suite:

| Suite | Coverage |
| --- | --- |
| runner-reporting | Acceptance totals, skip reasons and sanitizer-failure accounting |
| configuration | Shared JSON/C checks and actual CLI precedence, identity/path/topology/default/refusal cases |
| command-codec | All 36 opcodes, fixed-width/canonical/native-packed vectors, malformed data, direct-apply rejection and legacy preservation |
| metadata-transactions | Real RocksDB atomicity, preconditions, receipts/results, counters, concurrency, uncertain writes and restart |
| single-node-raft | Real single-member election, persistence, restart, kill points and write-error recovery |
| multi-node-cluster | Real voting, failover, quorum, partitions, catch-up, identities/membership and independent physical stores |
| metadata-routing-fences | Typed settings, conflicts, SQL/direct-write/legacy-side-effect fences, peer-version rejection |
| checkpoints | Snapshot-store validation, real publication/compaction/transfer/restart/crash/recovery and physical isolation |
| allocation | Typed u64 scopes, limits, atomic composition, real reservations, replay/failover/checkpoints and normal-endpoint refusal |
| ec-placement-physical | Existing EC/replica codec, placement, physical allocation and TCP cases, with EC enabled and disabled |
| stage0-safeguards | Four-storage/three-voter production checks, untouched populated paths, concurrent/aliased Unix socket ownership, durable-response trace and Stage 1 fences |

Each suite log, build log, results.json and SUMMARY.txt is retained. JSON records
command-runner status, exit code, elapsed seconds, failures/skips/reasons, parsed
Python case counts, C PASS summaries and sanitizer diagnostics. C assertion totals
are deliberately not invented: C evidence is its real runner status and emitted
coverage summaries. Suite counts and Python case counts are separate measures.
A skipped/unavailable test never becomes a passing suite. Python skipped cases also
prevent complete acceptance. Targeted runs cannot declare Stage 0 accepted.

A nonzero exit, sanitizer diagnostic (even with zero exit), failed build, skipped
required suite/case, missing dependency, interrupted run or watchdog timeout prevents
full acceptance. The default watchdog is 900 seconds per runner; it kills the isolated
test process group on timeout rather than leaving test guards alive. Unavailable local
socket permissions are recorded as explicit skips, while independent non-network
suites can still execute. The overall command fails if required coverage is skipped.

## Dependencies and permissions

Requirements include Python 3, bash, gcc/g++, make, pkg-config, mysql_config/MariaDB
headers/client library, timeout, rg, cmp and find; installed C libraft **0.22.1**,
libuv, RocksDB, OpenSSL, liberasurecode, and the existing build's brpc/gflags/protobuf
libraries. The normal Makefile/version assertion remains the authoritative build
check. Runtime package versions are saved when available. No live SQL server or
running external Raft cluster is required.

Integration needs Unix sockets and loopback TCP (127.0.0.1, plus 127.0.0.2 for the
existing partition proxies), process creation/signals/SIGKILL, private /tmp storage,
normal RocksDB/libraft fsync/O_TMPFILE facilities, and sanitizer-compatible process
inspection. Restricted sandboxes may need explicit permission for sockets or LSan;
a permission failure is not passing acceptance. Test environment configuration/fault
selectors are isolated. Sanitized runs force leak checking and halt on sanitizer errors;
options propagate to CLI child processes. Shared installed libraries are prebuilt,
not instrumented; repository C test/guard code is instrumented. The unwrapped allocation
endpoint-refusal guard is linked from the same selected normal/sanitized objects.
Per-suite sanitizer log paths also retain child-process diagnostics independently
of captured stderr. Those files are appended to the runner log and scanned even
when an expected-error CLI assertion would otherwise accept a nonzero child exit.

The existing EC runner intentionally maps ISA-L selection to the real portable
liberasurecode RS backend, not simulated erasure coding, and tests missing-backend
behavior explicitly. Its pass does **not** certify native production ISA-L deployment,
4+2 physical failure domains, durable receiver acknowledgment or end-to-end publication.
Those qualifications remain production blockers. Likewise production activation and
nonexistent Stage 1 filesystem operations are not tests silently marked passing:
production/configuration refusal and unsupported-operation fences are tested instead.

## Protocol and persisted-format ledger

| Format | Current version/encoding | Compatibility evidence / ownership |
| --- | --- | --- |
| HGRP peer preface | v4, 40 bytes, BE version/reserved plus manifest digest | Real peer refusal for v1/v2/v3; compatibility binding, not TLS |
| HGRC command envelope | v1, 16-byte BE header, max 16384-byte payload | All 36 stable opcodes/native-packed/fuzz/truncation vectors; unversioned ambiguous opcode 9 rejects |
| Implemented opcodes | 53 setting put; 54 settings batch; 55 internal reservation | Only 53/54 have normal mutation RPCs; codec support for other commands is not activation |
| HGRS checkpoint | v1, 88-byte BE header, ordered length-delimited records, trailing SHA-256 | Bounds 32 MiB/131072 records; cluster/group/position/membership/control checks; corrupted/missing history refusal |
| NUL HGTX control keys | key v1, explicit kind/length/index | Unknown/malformed controls reject; separate from legacy ASCII prefixes |
| HGTM / HGAP / HGTR / HGCT | value schema v1 | Manifest, applied receipt head, results/receipts and generic u64 counter policy; sync atomic application and replay |
| HGAC typed counter name | schema v1, 24-byte BE name inside HGCT counter key | Cluster/type/origin/policy validation and monotonic checkpoint recovery; no inode UUID |
| HGAR reservation result | schema v1, 24 bytes, BE first/count | Original ranges survive retry, replay and failover |
| gs / HGSV | key/value schema v1 | Guard-admin settings; not SQL policy activation |
| HGDV local binding | v1, explicit BE cluster/node/strings/ports/pair token | Development store pair and root completion marker; no automatic replacement |
| HGDC cluster-test binding | v2, HGDV fields plus paths/bind/group digest | KV/Raft/root pair and reserved-directory ownership prevent store mixing |
| HGCM membership manifest | v1, canonical explicit membership plus native genesis archive | Shared once-prepared immutable group; validates identities/roles/endpoints/digest/size; no rebootstrap |
| HGAF local failure file | v1, 32 bytes, BE count/failed term/index | Local diagnostic, excluded from portable metadata |
| Control socket owner sidecar | Empty owner-only local flock file | Canonical pathname, no symlink/hard-link/nonempty-file adoption; not metadata or checkpoint content |
| Native libraft files | Installed 0.22.1 format and lifecycle | Configuration, log segments and snapshot envelope owned by the pinned library; never reimplemented/copied as a live DB |
| ed local bytes | Existing native-u64 fragment handle key and opaque bytes | Excluded; node-local testing protocol unchanged |
| ea local counter | Existing LE u32 node key and LE u32 high-water | Excluded; independently synchronous physical reservation |
| es / h2 / vb / vif and legacy metadata prefixes | Existing native/legacy formats, unadopted | Managed mutation fences and checkpoint refusal; no new ownership or automatic migration |
| HIFSREP replica/native EC fragments | Existing versioned replica header / liberasurecode native layout | Existing codec regression only; hashing/placement/protocol algorithms unchanged |

See [RAFT_COMMAND_FORMAT.md](RAFT_COMMAND_FORMAT.md),
[METADATA_TRANSACTIONS.md](METADATA_TRANSACTIONS.md), [CHECKPOINTS.md](CHECKPOINTS.md),
[ALLOCATION.md](ALLOCATION.md), [CLUSTER_TEST.md](CLUSTER_TEST.md) and
[REAL_RAFT.md](REAL_RAFT.md) for exact layouts and lifecycle contracts.

Commit 9 adds no protocol or persisted-format version. Older incompatible peer groups
require the documented coordinated upgrade to v4. Existing supported Stage 0 stores
restart with the same bindings/manifest and without --initialize/--prepare-cluster.
Do not downgrade past commands/checkpoints an older binary cannot understand. Do not
adopt legacy stores or rewrite inode/counter/SQL data automatically.

## Acceptance interpretation

A successful full normal and sanitized run establishes the tested infrastructure
baseline and its explicit fences. It does not qualify production filesystem operation,
arbitrary hardware power loss/media failure, authenticated networking, cloud failure
domains, SQL ownership migration or functioning namespace/content paths. Review
[PRODUCTION_READINESS.md](PRODUCTION_READINESS.md) before any activation decision and
[STAGE1_PLAN.md](STAGE1_PLAN.md) before future implementation. Final run evidence and
actual acceptance totals are in COMMIT9_RESULTS.md and its linked artifact locations.
