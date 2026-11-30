# Consolidated foundational Stage 1 acceptance

Starting accepted commit: `2edaf1120799fa353e123abb8be26e2c0b2018ea` (S1-7A).
Local-only stage1-development, `/home/ktrotman/Documents/source/hiveFS-stage1`, no upstream.
This is S1-FINAL only. Production remains disabled; no S1-8A, Stage 2, client or feature
implementation is authorized. The final commit cannot contain its own hash: the completion
response and checksummed external `commit.json` / clean-source provenance identify it.
The committed tree is independently verified without either owner edit or generated files.

## Scope and architectural findings

Actual codec, graph, namespace planner, typed transaction staging, read/barrier, snapshot,
allocation, binding and consensus source was reviewed, with executed test evidence. The
acceptance source audit compares 90 reviewed runtime C/header/definition files byte-for-byte
with accepted S1-7A and reuses the authoritative mutation audit. No runtime defect requiring
a production-code correction was found. Tests, reporting/build helpers and documentation
are the acceptance changes. Historical operation completion reports are not rewritten.

| Architectural requirement | Actual implementation / finding |
| --- | --- |
| Immutable composite identity; independent CAS256 | INODE key is origin+inode, independent of type/path; rename/link/removal do not allocate or rekey it. No content/CAS publication is added. |
| Global lookup, logical volume independent of placement | Direct point lookup needs no namespace/root traversal; volume holds logical ID/root/generation, no physical location. Future policy can constrain placement without altering logical identities. |
| Independent parent/child origins and future views | Both OIDs encoded independently. Current same-origin graph/operation policy is explicit and can later be reviewed without replacing identity/key layout. No speculative foreign operations/junction schema. |
| Protected roots and allocation authority | Existing `(V,11)` root/self-parent and anchor checks; ordinary allocation starts12, counters cover records and never decrease/reuse. Independent clusters may collide numerically; no federation uniqueness claim. |
| Exact namespace graph | Dentry/reverse alias equality includes raw name, child/type/relationship generation; incoming links and immediate subdirectories recomputed/validated; canonical active-directory forest and cycles checked. Counts are not finalized POSIX nlink. |
| Qualified stale references | Parent generation and/or full child OID+inode generation; relationship continuity increments on move, alone is not a key-incarnation proof. Reused names can start relationship1 with new identity. |
| Lifecycle and lifetime separation | Active/retained explicit, detached ordinary directory distinct from root; retained has no ordinary relationships/children, cannot mutate/resurrect, survives recovery byte-for-byte. Namespace absence is not reclamation safety. |
| Determinism and atomicity | Replicated timestamps/conditions and canonical fingerprints; planner obtains serialized prior state, engine rechecks exact records and stages one sync-WAL batch with results/receipts/actual positions. No replica-local time or replacement edits from clients. |
| Read consistency and cursors | Real leader/barrier then one pinned view; parent generation invalidates membership cursors, child-only attributes preserve parent cursors. Retained directory enumeration refuses. No stale/SQL fallback. |

No architectural contradiction was found in the qualified private subset. Documentation
had contradictory stacked “current” version notices and a Stage 0 readiness table claiming
already implemented namespace features were disabled. Those are corrected by the central
[registry](PROTOCOL_FORMAT_REGISTRY.md), current backlog and roadmap; earlier stage-specific
layouts/evidence remain historical. Deferring external service/content/client/lifetime
features is safe only with private trusted-admin access, empty ordinary content and
indefinite retention. It does not establish mounted or production filesystem correctness.

## One persistent cluster, independent expected-state oracle

The new integrated workload uses three real voters plus a nonvoting learner, actual
libraft/RocksDB and existing restricted administrative operations. A separate Python
contract model predicts identities, all inode attributes/timestamps/generations/lifecycles,
volume/anchor records, relationship generations, reverse aliases and allocation high-waters.
Concurrent successes are ordered by actual committed command index; read pages must match
the resulting serialized prefix. The observer decodes stopped private stores and compares
the complete record set/position/counters. Raw retained key+value hashes must remain exact;
independently seeded node-local ed/ea bytes/counters keep their own invariant digests.

One history covers bootstrap, three independent volumes/unattached roots, nested directories,
all five supported nondirectory types, attributes, multiple links, page generation rules,
same/cross-parent rename and subtree movement, explicit replacement, individual/final alias
removal, retained inspection, empty rmdir, resurrection refusal, name reuse/new OID,
idempotent original outcomes and deterministic conflicts. Concurrent creates/links and
authoritative pages use the same history. It ends with 96 inodes/19 ordinary edges and
matching reverse aliases; this is a small correctness workload, not a capacity benchmark.

Durability phases retain original bindings/manifest/Raft history: same-store restarts,
actual leader death after commit before apply, majority replacement, minority quorum loss
and unknown-outcome identical retries, complete retained-log replay, native checkpoint
construction/compaction, lagging voter and learner installation and whole-cluster restart.
One explicit earlier PRIVATE RocksDB prefix is captured and later restored only for the
replay test, preserving Raft history/local physical seed; this fixture is not an operator
rollback/adoption procedure. No initialize/prepare is used to recover existing nodes.
The final invalid-graph snapshot install must refuse with unchanged authoritative digest
and position. Fine-grained operation suites retain corrupt checkpoint/graph, immutable
retained record, uncertain write, kill-boundary and full-history coverage.

## Consensus ordering review

[LIBRAFT_INTEGRATION.md](LIBRAFT_INTEGRATION.md) records the exact predicates, native
0.22.1 source context, installed library hashes and upgrade requalification obligations.
Two followers can form a legitimate majority before leader local completion; HiveFS still
requires its own backend-confirmed prefix before FSM application. Only successful
current-term AppendEntriesResult hints above that prefix are dropped. Higher terms,
rejections and native leadership/backtracking remain untouched. Native retry after actual
local completion supplies progress; no quorum/ack/index fabrication or retry queue.
Independent FSM fail-stop, earlier follower commit-hint clamp, snapshot overlap ownership
and recovery safeguards remain byte-identical. Repeated indefinite storage delays can
cause elections/deadlines: no unconditional liveness or latency bound is claimed.

The actual accepted S1-6A comparison with 350 ms worker completion delay must fail-stop74
before metadata success, reproducing the original condition. Current repeated 175 ms delays
then a 1000 ms hold across isolation/leader replacement, minority refusal, healing and restart
must preserve valid actual positions and original request results. Comparison/current
process observations and logs are archived, not merely earlier report assertions. Real
library dependencies are prebuilt; sanitizer instrumentation does not cover their internals.
A substantial consensus redesign was neither needed nor performed.

## Compatibility and persistence ownership

The acceptance changes no protocol/persistent bytes or versions. Current HGRP10/HGRS7,
HGRC1, HGFS1 and active HGFR1/retained HGFR2 remain accepted. The centralized
[format registry](PROTOCOL_FORMAT_REGISTRY.md) inventories source-owned magic, versions,
reader/writer restrictions, introduction history, results, counters, controls, bindings,
diagnostics, frames and the 46-opcode authoritative definitions. External library formats
and SHA-256/EC are distinguished from HiveFS identifiers.

The existing runners build actual accepted Stage 0, S1-2B, S1-5A, S1-4A, S1-4B and S1-6A
sources at exact pinned commits. They exercise supported same-store upgrades, incompatible
live peers, unknown retained commands, compacted newer checkpoints and retained-record
refusal. All43 pre-S1-7A vectors compare byte-identically; current 46-opcode golden/packed/
truncation checks remain. Coordinated all-member stop/upgrade/restart preserves stores,
identities/manifest/bindings/history; source-only downgrade or deleting history is unsupported.

One existing engine owns authoritative transaction persistence. Narrow typed plans/staging
cannot be invoked as arbitrary NUL-key edits; generic get/put/delete fences remain.
No SQL/raw KV bypass or new database/raw write owner. Snapshot-store atomic installation
is a separately validated recovery responsibility, not an alternate namespace writer.
Legacy SQL artifact snapshots, native Raft checkpoints and future filesystem snapshots
remain different responsibilities. Shared codec/graph/transaction validators are reused
without adding namespace policy to physical transfer or filesystem snapshot semantics.
Maintenance hazards remain large decoded/stack structures, version-pinned library guards,
legacy disabled subsystem breadth and history/capacity growth; no cosmetic code rewrite.

A demonstrated test-build defect was corrected: older runners invoked `git archive` from
guard_dir, producing a subdirectory-rooted archive while expecting repository-root paths.
The common test-only builder now resolves repository top level, retains the exact pinned
revision/build log/binary SHA and reuses a private per-run cache. No accepted source is
patched. First failed ordering-build evidence is retained. A source-audit assertion was
also corrected to recognize magic expressed as a literal character array; no format was
renamed. Reporter unit checks cover skip/failure/diagnostic/warning accounting.

## Executed verification and evidence provenance

The unified [test-stage1 runner](tests/README.md) imports the 11 Stage 0 suites and adds 13
Stage 1 suites, including existing C/static/operation tests, the integrated workload and
ordering comparison. Counts describe runner suites and unittest process cases, never
invented C assertion totals or daemon counts. Strict ASan/UBSan artifacts cause failure
regardless of a swallowed subprocess stderr/exit. All skip reasons remain visible and
prevent acceptance. Preparatory normal verification preceded the final evidence-retention hooks; final isolated
commit runs are authoritative. Completed preparatory results are recorded below, and the
exact-commit results/provenance are retained in the external archive.

| Preparatory complete run | Normal | Strict ASan/UBSan |
| --- | --- | --- |
| Runner suites passed | 24 | 24 |
| Python cases passed (includes reporter units) | 162 | 162 |
| CLI/network process cases passed | 152 | 152 |
| C/static PASS summary occurrences | 77 | 77 |
| Failures (suites) | 0 | 0 |
| Skips (suites) | 0 | 0 |
| Runtime sanitizer diagnostics | 0 | 0 |
| Suite compiler warning lines | 0 | 10 |
| Fresh normal guard build warning lines | 0 | 0 |
| Duration, seconds | 516.629 | 676.568 |

| Suite | Python cases (process unless reporter) | C/static PASS summaries | Normal seconds | Sanitizer seconds |
| --- | --- | --- | --- | --- |
| runner-reporting | 5 | 0 / 0 | 0.064 | 0.064 |
| configuration | 20 | 3 / 3 | 1.216 | 9.983 |
| command-codec | 0 | 10 / 10 | 1.968 | 2.87 |
| metadata-transactions | 0 | 10 / 10 | 2.369 | 2.77 |
| single-node-raft | 7 | 0 / 0 | 7.379 | 14.542 |
| multi-node-cluster | 11 | 0 / 0 | 65.55 | 80.281 |
| metadata-routing-fences | 10 | 8 / 8 | 44.707 | 56.432 |
| checkpoints | 9 | 1 / 1 | 41.1 | 48.364 |
| allocation | 11 | 2 / 2 | 42.652 | 49.615 |
| ec-placement-physical | 0 | 0 / 0 | 1.918 | 3.421 |
| stage0-safeguards | 10 | 0 / 0 | 2.118 | 8.48 |
| stage1-reporting | 5 | 0 / 0 | 0.064 | 0.064 |
| stage1-source-audit | 0 | 10 / 10 | 0.315 | 0.315 |
| filesystem-codecs | 0 | 10 / 10 | 1.517 | 2.369 |
| filesystem-graph-checkpoints | 0 | 4 / 4 | 3.571 | 5.575 |
| filesystem-recovery | 5 | 0 / 0 | 16.849 | 22.359 |
| filesystem-volumes | 12 | 1 / 1 | 34.483 | 51.769 |
| filesystem-reads | 9 | 2 / 2 | 25.166 | 31.327 |
| filesystem-create | 9 | 1 / 1 | 32.83 | 43.001 |
| filesystem-special-attributes | 11 | 4 / 4 | 42.95 | 51.217 |
| filesystem-link-rename | 12 | 5 / 5 | 45.104 | 58.531 |
| filesystem-retained-replacement | 13 | 3 / 3 | 65.038 | 80.476 |
| integrated-namespace | 1 | 1 / 1 | 25.262 | 32.031 |
| consensus-ordering | 2 | 2 / 2 | 9.482 | 17.751 |

Every listed suite passed in both modes; Python failures/errors/skips are zero. C/static
summary counts are occurrences, not unique assertions; EC portable RS checks pass via their
runner even without a PASS-prefixed summary. Existing sanitizer EC compiler warnings
are listed verbatim in results.json/per-suite logs and remain unresolved in the production
backlog. Actual accepted baseline build logs have zero compiler warnings. Expected older
binary fail-stop assertions are passing compatibility/regression cases, not hidden failures.
The initial ordering archive-path failure and source-audit literal-array mismatch are
retained separately. No product validation or durability condition was weakened.

Clean-source verification uses a detached temporary Git worktree of the final acceptance
commit, freshly built with no copied owner edits or untracked artifacts, and runs both
complete modes. External provenance records the exact commit/tree, clean status, commands,
results and hashes. If a correction changes that tree, both modes must be repeated for
the corrected final commit. The source archive/build baselines are not committed or copied
into the durable evidence archive as generated trees/binaries/databases.

Evidence root: `/tmp/hivefs-stage1-final-w6msg12y/`. A checksummed durable copy is retained
under `hiveFS-development-archive/stage1/s1-final-<commit>-<UTC>/`, identified exactly in the
completion response. Prior milestone evidence is preserved. The final tested commit and
post-commit clean-run results belong to that external provenance because a commit cannot
include its own hash. Earlier failed/partial logs remain with explanations; they are not
counted as passing. Process crashes/injected uncertain errors are not hardware power-loss,
hostile-peer, native ISA-L, production authentication or scale qualification.

## Limits, closure and preservation

[STAGE1_RESOURCES.md](STAGE1_RESOURCES.md) consolidates current byte/record/page/frame/
transaction/structure/stack/ancestry limits and measured versus theoretical bounds. The
32MiB/131072-record checkpoint caps remain; retained objects and original results/receipts
accumulate indefinitely. Export/transfer use synchronous/full-buffer paths; deep ancestry
can block the serialized loop. These are availability/capacity/performance blockers,
not permanent filesystem capacities. No unrelated limit increase or optimization.

[PRODUCTION_READINESS.md](PRODUCTION_READINESS.md) is the authoritative remaining backlog.
[STAGE1_PLAN.md](STAGE1_PLAN.md) transfers S1-6B to proposed Stage 2 volume management,
defers S1-8A implementation until volume/content/client contracts, preserves security/fencing
requirements in earlier work, keeps S1-9 conditional and moves S1-10A/B to Stage 4. Recommended
Stage 2 start is ownership/volume/view/storage-policy contract review with a separately
bounded authorization. No deferred feature is implemented by acceptance. Handles/leases/
pins, snapshot/version/CAS reachability and safe final GC remain necessary before reclaim.

Owner files are preserved and excluded from this commit:

- Stage 1 `hive/guard/S1_4B_RESULTS.md`, initial/final SHA-256
  `efd79f290378b5a23b1f3fafb9cd79b52f3160017a36a21ebd7a0e3f3130260e`, remains uncommitted.
- Original worktree README.md, initial/final authorized SHA-256
  `9e2bb1ecd1f4b6ab8229688d80fb5e6be66b794a3f428299129de9cdf8762e63`, remains in place.

External initial/final original status/hashes and all protected refs verify preservation;
only local stage1-development advances. No stash/reset/discard of owner changes, upstream,
remote publication, main/history/tag move or new milestone reference. Production stays
disabled. Stop for owner review/publication authorization; do not begin S1-8A or Stage 2.

## Changed-file inventory

- `hive/guard/ALLOCATION.md`
- `hive/guard/CHECKPOINTS.md`
- `hive/guard/CLUSTER_TEST.md`
- `hive/guard/FILESYSTEM_ATTRIBUTES.md`
- `hive/guard/FILESYSTEM_BOOTSTRAP.md`
- `hive/guard/FILESYSTEM_CODEC_FORMAT.md`
- `hive/guard/FILESYSTEM_CREATION.md`
- `hive/guard/FILESYSTEM_GRAPH_VALIDATION.md`
- `hive/guard/FILESYSTEM_READS.md`
- `hive/guard/FILESYSTEM_SPECIAL_OBJECTS.md`
- `hive/guard/LIBRAFT_INTEGRATION.md`
- `hive/guard/Makefile`
- `hive/guard/PRODUCTION_READINESS.md`
- `hive/guard/PROTOCOL_FORMAT_REGISTRY.md`
- `hive/guard/REAL_RAFT.md`
- `hive/guard/STAGE1_ACCEPTANCE.md`
- `hive/guard/STAGE1_PLAN.md`
- `hive/guard/STAGE1_RESOURCES.md`
- `hive/guard/tests/README.md`
- `hive/guard/tests/accepted_baseline.sh`
- `hive/guard/tests/fs_acceptance_inspect.c`
- `hive/guard/tests/raft_integration_faults.c`
- `hive/guard/tests/run_fs_create_tests.sh`
- `hive/guard/tests/run_fs_lifecycle_tests.sh`
- `hive/guard/tests/run_fs_namespace_tests.sh`
- `hive/guard/tests/run_fs_recovery_tests.sh`
- `hive/guard/tests/run_fs_special_tests.sh`
- `hive/guard/tests/run_fs_volume_tests.sh`
- `hive/guard/tests/run_stage0_tests.py`
- `hive/guard/tests/run_stage1_integrated_tests.sh`
- `hive/guard/tests/run_stage1_ordering_tests.sh`
- `hive/guard/tests/run_stage1_tests.py`
- `hive/guard/tests/stage1_namespace_model.py`
- `hive/guard/tests/test_stage1_audit.py`
- `hive/guard/tests/test_stage1_integrated.py`
- `hive/guard/tests/test_stage1_ordering.py`
- `hive/guard/tests/test_stage1_runner.py`
