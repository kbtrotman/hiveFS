# Stage 1 resource and scalability inventory

These are current application bounds and verification observations, not permanent
filesystem capacity promises. No acceptance limit is increased. Existing libraries'
caches, allocator overhead, JSON machinery and OS resources are additional. Production
qualification needs measured workload/topology/hardware budgets, not sizeof alone.

| Current bound / observation | Effect | Required qualification |
| --- | --- | --- |
| HGRS32MiB including checksum;131072 records; keys1024/replicated values1MiB | Capacity/availability: capture refuses before compaction when full, previous checkpoint/log retained; growing logs can exhaust disk | Capacity monitoring/reserve, larger or streamed design, compatible bounded processing and reviewed history retention |
| Every original result/request/receipt retained indefinitely | Capacity: retry/history proofs survive; no safe pruning contract | Retry horizon, durable deduplication/history proofs and failure tests before pruning |
| Final-unlinked inodes retained indefinitely with complete payload | Capacity: consumes the same checkpoint caps; no automatic final deletion | Fenced handles/pins, versions/snapshots/CAS reachability and crash-safe GC contract |
| Synchronous sequence-snapshot export on Raft loop, complete-buffer native transfer/install | Performance/availability/memory; application bounds checked after native receive | Bounded-memory transfer, cancellation/ownership and hostile-peer resource controls; no ad hoc second transport |
| Pages1..8 entries, exact entries JSON640..2048 bytes; basic worst entry616 bytes | Bounded work; many read barriers for large directories | Measure pagination under churn and administrative/client workloads |
| HGFC cursor107..361 bytes, one inode get plus seek and <=P+1 inspected rows/<=9 advances per basic page | No per-entry inode get or server session; parent generation can conservatively stale a page | Cursor restart/client behavior and bounded client paging design |
| Every authoritative typed read uses leader/barrier then one RocksDB sequence view | Performance/availability: quorum/leader dependency; no stale fallback | Barrier overhead, batching/read-index options with preserved semantics |
| Transaction1024 writes/4MiB staged data/1MiB values/4096-byte result | Correctness/resource refusal bounds, unchanged | Workload sizing and failure handling; never split an advertised atomic operation |
| HGFS maximum key295 bytes; active symlink value4213, retained4214 | Encoding/memory bounds; no physical content publication | Maximum target/frame/codec/recovery tests; count retained metadata in capacity planning |
| Native decoded inode4248, RaftCmd6080, read result7280 bytes | Memory/cache/concurrency backlog, not wire sizes | Reduce representation only under separate reviewed optimization; measure active jobs/stacks/caches |
| Complete namespace plan nine rows,76776-byte heap | Fixed transaction temporary memory, freed on all exits | Concurrent workload and stack/heap budget |
| GCC O2 prepare43136/relationship18016/engine4672-byte stack frames | Compiler-specific nested frames, not total stack or sanitizer budget | Target compiler/platform stack and sanitizer qualification |
| Constant-memory iterative Brent ancestry, <=524288 point gets | O(depth) directory movement, no subtree scan; can block serialized FSM/heartbeats and cause elections/deadlines | Cold-storage/tail-latency/overload/election tests; accepted40000-depth graphs must remain valid |
| Graph O(N log N), O(N) workspace,32 bytes/row on measured platform (~4MiB at cap) | Startup/checkpoint validation cost, no full graph scan per ordinary mutation | Startup/recovery scale and memory/latency bounds |
| Ordinary admin4096-byte framing, response<=4095; marked extension12288 only special-create/readlink | Transport capacity, no general external API | Maximum raw name/target tests; future authenticated versioned client contract |

Namespace-only keyed work: link<=11 relevant gets +2 begin-control/request reads,4 puts;
same-parent old rename<=15+2 gets,4 puts/2 deletes; cross-parent<=17+2 gets,5 puts/2 deletes.
Unlink/empty rmdir<=14 gets including begin reads,2 puts/2 deletes. Rmdir adds one child-prefix
seek, at most one observed row, no iterator advances; observed nonempty adds two exact
alias/child reads. Occupied replacement same-parent<=21 gets,5 puts/3 deletes; cross-parent
<=23 gets,6 puts/3 deletes. Directory movement adds ancestry-depth gets. Counts exclude
barrier/receipt-chain startup/checkpoint/library-internal work. No subtree/directory scan.

Maximum staged filesystem key/value bytes (including deletion keys) are4966 removal,
10705 same-parent and10860 cross-parent occupied replacement; existing controls keep
these cases below16KiB. Maximum new removal command476/aligned480, replacement783/aligned784;
HGNS64/HGLR104 results. Ordinary maximum name255 raw bytes, inline symlink target4096.
No namespace operation changes physical placement or allocates content.

The accepted real RocksDB40000-depth fixture observed40020 point gets; earlier S1-6A
warm CPU measurements0.068s normal/0.361s sanitizer are fixture observations, not cold-disk
latency promises. Full acceptance retains120005-row/40000-directory graph fixtures and
>32MiB valid Stage 0 control-history reopen while export still refuses the cap. Integrated
process tests are small four-process correctness workloads, not production scalability.

See [FILESYSTEM_LIFECYCLE.md](FILESYSTEM_LIFECYCLE.md) for exact operation bounds and
[PRODUCTION_READINESS.md](PRODUCTION_READINESS.md) for blockers. Availability during
arbitrary I/O stalls, hardware power loss, media corruption, hostile transport and
native ISA-L are not qualified by process-crash/sanitizer success.
