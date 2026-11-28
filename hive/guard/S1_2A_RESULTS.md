# S1-2A results: amendments and portable foundational codecs

Accepted S1-1 base: `28b34664bea05707d873042dd84a247a6c174b56`; Stage 0 remains
`939e965b`. Worktree `/home/ktrotman/Documents/source/hiveFS-stage1`, branch
stage1-development, local-only with no upstream. Stop boundary: S1-2A only.

## Architectural amendments

Contracts, conceptual record model, decision register, migration disposition and
roadmap now distinguish logical volume existence from physical placement, direct
global object lookup from the presented/volume namespaces, and immutable origin from
administrative ownership/billing/view/storage policy. The INODE key family itself
provides composite-keyed object addressing; no global registry or extra identity.
Volume roots remain ordinary directory identities `(V,11)` with self-parent; the
anchor selects the presented entry point and is not a lookup prerequisite.

Independent parent/child origins and type-independent identity keys preserve future
foreign relationships and eligible directory/root junction targets. No junction
schema or operation is implemented. Junction management, advanced volume administration,
placement policies/tiers, charging, ownership transfer and retirement move to separately
authorized volume-management work; S1-6B prerequisites remain in the backlog. Fresh
isolated development is approved with all legacy datasets preserved. The codec module
opens/initializes no store; regression suites use fresh private test databases only. All D01–D16 dispositions are recorded.

## Implemented formats and functions

[hive_guard_fs_codec.c](hive_guard_fs_codec.c) owns pure validation/encode/decode;
[hive_guard_fs_codec.h](hive_guard_fs_codec.h) defines decoded C data, not a wire ABI.
No DB/transaction/allocator/consensus/time/random/mode implementation is added.
[FILESYSTEM_CODEC_FORMAT.md](FILESYSTEM_CODEC_FORMAT.md) gives all offsets and rules:

- OID: 16 bytes, BE origin u64 + inode u64; origin>0, root 11 or ordinary >=12.
- Key schema v1: NUL HGFS + schema u8 + kind u8. Kinds 1..5 are volume, inode,
  dentry, reverse ordinary alias and namespace anchor. Direct INODE lookup key is
  exactly header + OID, independent of roots/paths/current volume/placement.
- Dentry key: parent OID + raw name + terminal zero. Reverse alias: child OID +
  parent OID + raw name + terminal zero. Names 1..255 bytes, no NUL/slash/dot names;
  no length-first sort or normalization. Parent/child prefixes are isolated.
- Value HGFR v1: explicit 16-byte BE envelope, kind/version/zero reserved fields
  and exact u32 payload length. Maximum key 295 bytes, value 317 bytes.
- Volume/anchor: 48 bytes. Volume is logical ID/root/generation only, without any
  physical assignment, policy/capacity reservation or retirement field.
- Inode: 116 bytes empty regular, 132 bytes directory. OID/type/explicit content
  state, u32 mode/owners, u64 generation/size/counts, three i64-second/u32-nanosecond
  timestamps and directory-only canonical parent. No authoritative filename.
- Dentry/alias values: 63..317 bytes; separate parent and child OIDs, type hint,
  generation, explicit name length/bytes. Key/value duplicated fields must agree.

Identity/name/key/record validators are shared for future operations/checkpoint work.
Encode/decode failure does not partially publish output. Native padding and enum size
do not enter bytes. Local validation is not graph existence, count/alias consistency,
authorization, namespace mutation or a permitted cross-volume operation.

## Changed files

| Files | Actual change |
| --- | --- |
| hive_guard_fs_codec.c / hive_guard_fs_codec.h | New standalone codec and validation API; no callers in authoritative routing |
| tests/test_fs_codec.c | Seven golden records, boundaries, ordering, negative/fuzz/mutation/output-publication tests |
| tests/fs_codec_vectors.h | Independent fixed-width BE golden fixtures |
| tests/test_fs_codec_fences.c | Actual existing snapshot-classifier rejection for every new family, with no store opened |
| tests/run_fs_codec_tests.sh | Normal and packed/short-enum builds, sanitizer support and actual classifier fence link |
| Makefile | test-fs-codec target; existing wildcard build links the unused module, no runtime activation |
| tests/README.md / FILESYSTEM_CODEC_FORMAT.md | Reproducible commands, exact schemas, validation and supported/deferred responsibilities |
| FILESYSTEM_NAMESPACE_CONTRACTS.md / FILESYSTEM_RECORD_MODEL.md | Approved logical/global/origin/view/physical distinctions and current codec subset |
| S1_1_REVIEW.md | Explicit approved/deferred D01–D16 dispositions; historical S1-1 verification remains distinguished |
| FILESYSTEM_MIGRATION_ASSESSMENT.md | Approved fresh-isolated development path, full legacy preservation and no adoption |
| STAGE1_PLAN.md | Amended scope, direct global lookup in S1-5A and S1-6B transfer to future volume management |
| S1_2A_RESULTS.md | This completion report |

## Executed verification

| Command / check | Actual result |
| --- | --- |
| make -C hive/guard test-fs-codec | Passed: native + packed/short-enum full runs and identical golden bytes; actual adoption fence passed |
| SANITIZE=1 make -C hive/guard test-fs-codec, strict ASan/UBSan options | Same passed, no sanitizer diagnostic, including full packed-layout decode |
| make -C hive/guard test-stage0 | 11/11 suites passed, 83/83 Python cases plus existing C/static checks; 0 failures/skips, 212.004 s |
| SANITIZE=1 make -C hive/guard test-stage0 | Same passed, 0 failures/skips/runtime sanitizer diagnostics, 263.119 s |
| python3 hive/guard/tests/test_mutation_audit.py | Passed: raw SQL/KV sink owners, all 36 opcodes and SQL table inventory unchanged |
| Documentation links, schema-offset/length review, source scope and git whitespace checks | Passed as recorded in local verification evidence |

Each native/packed codec executable exercises seven independent golden key/value
pairs covering all five families, OID golden bytes, 775 truncated prefixes, 5000
arbitrary frames and 7000 valid-frame mutations. Accepted mutations must re-encode
canonically; failed decodes preserve sentinel output. Dedicated cases cover reserved
IDs, root/parent semantics, same inode/different origins, foreign-parent schema,
multiple ordinary aliases, raw-byte name order and parent/child prefix isolation,
maximum names/owners/counts/generations, signed timestamp limits, unknown versions/
kinds/types, invalid names/times/reserved fields, lengths and key/value agreement.
These are C harness cases, not an invented Python case count. Cross-volume mutations
and namespace operations are not simulated as passing tests.

Two initial test expectations were corrected: changing a valid nonzero generation
is allowed, and a dentry's child is a value, not duplicated in its parent/name key.
Reverse-alias child and all actually duplicated fields remain strictly checked.
No validation was weakened to accept those test vectors. Final tests all pass.

Normal fresh daemon builds and the new codec builds were warning-free. The existing
EC sanitizer build emits shared-logger/FORTIFY null-format warnings; no unrelated
logger changes were made. Installed libraft 0.22.1, libuv 1.48.0 and RocksDB 8.9.1
are real prebuilt libraries; sanitizers instrument repository code. Existing EC
regressions use the real portable RS backend, not native ISA-L qualification.
Local networking/process/sanitizer permissions were available; no test was skipped.

Evidence: `/tmp/hivefs-s1-2a-u44svqcf/`, including fs-codec-final-normal.log,
fs-codec-final-asan.log, stage0-normal/ and stage0-asan/ per-suite/build logs/results.
Original file/ref snapshots and final preservation checks are recorded there. Logs,
binaries and databases are not committed.

## Deliberately deferred and remaining blockers

The complete approved v1 inode payload subset is empty regular files and directories.
Other types/nonempty sizes reject rather than guess a symlink target, special device,
version head, manifest, lifecycle, flags, policy or physical assignment schema. Keys
remain type independent for future symlinks/objects. Directory counts are internal,
not a promised POSIX nlink computation or quota/retention policy. Maximum u64 counts
are representable; later checked update/client-limit rules are not implemented.

No record family is adopted by managed checkpoints; the actual classifier rejects
all five. No peer protocol or existing persisted-format version changed. S1-2B must
separately implement graph/counter/relationship validation, scope/binding checks,
checkpoint export/install/replay and capability compatibility before writers. No new
namespace opcode, RPC or direct managed writer exists. No root/volume is created.

No CAS, EC, placement, SQL hash/SipHash, inode wire, Hi-Command, kernel/VFS or local-
cache format was changed. No pre-existing owner dataset was opened/migrated/reset;
legacy-format test fixtures are confined to fresh temporary regression stores. Global object
addressability does not implement authorization or remove future export/view checks.
All existing production blockers remain; production startup stays disabled.

Only local stage1-development is advanced by this commit. The original working tree,
main, historical branches, milestone tags and remote references are preserved; no
upstream or remote publication. **Stop for review after S1-2A. S1-2B is not authorized.**
