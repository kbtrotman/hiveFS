# Stage 1 closure and deferred roadmap

S1-7A `2edaf1120799fa353e123abb8be26e2c0b2018ea` is accepted. S1-FINAL authorizes
consolidated acceptance only. No S1-8A, Stage 2, migration, client work or production
activation is authorized. Review [STAGE1_ACCEPTANCE.md](STAGE1_ACCEPTANCE.md) and
[PRODUCTION_READINESS.md](PRODUCTION_READINESS.md).

## Accepted foundation

| Step | Implemented responsibility | Evidence |
| --- | --- | --- |
| S1-1 | Legacy/source inventory, architecture and D01–D16 decision register | [S1_1_REVIEW.md](S1_1_REVIEW.md) |
| S1-2A | Portable composite identities and volume/inode/dentry/alias/anchor codecs | [S1_2A_RESULTS.md](S1_2A_RESULTS.md) |
| S1-2B | Graph-aware checkpoint/recovery, allocation/relationship authority | [S1_2B_RESULTS.md](S1_2B_RESULTS.md) |
| S1-3A | Atomic explicit bootstrap and independent logical volume/root creation | [S1_3A_RESULTS.md](S1_3A_RESULTS.md) |
| S1-5A | Direct global lookup, consistent typed reads and bounded enumeration | [S1_5A_RESULTS.md](S1_5A_RESULTS.md) |
| S1-4A | Atomic empty regular file and ordinary directory creation | [S1_4A_RESULTS.md](S1_4A_RESULTS.md) |
| S1-4B | Inline symlink/FIFO/device metadata, narrow attribute updates | [S1_4B_RESULTS.md](S1_4B_RESULTS.md) |
| S1-6A | Ordinary nondirectory hard links and non-overwriting rename | [S1_6A_RESULTS.md](S1_6A_RESULTS.md) |
| S1-7A | Explicit retained lifecycle, unlink, empty rmdir, opt-in atomic replacement | [S1_7A_RESULTS.md](S1_7A_RESULTS.md) |
| S1-FINAL | Same-history distributed acceptance, consensus ordering qualification, format/resource/ownership audits and unified runner | [STAGE1_ACCEPTANCE.md](STAGE1_ACCEPTANCE.md) |

Persistent identity remains unsigned `(origin_volume_id,inode_id)` independently of
CAS256, path, access volume, administrative ownership and physical placement. Roots are
ordinary directory identities `(V,11)` with protected self-parent; the anchor chooses
governance, not direct object-addressing prerequisites. Independent parent/child origin
fields remain in codecs despite current same-origin operations/graph policy. No second
DIR identifier or registry is needed. Future views may reinterpret presented ancestry,
not rekey descendant object identities. Cluster-scoped volume allocation does not prove
cross-cluster uniqueness.

Namespace removal, indefinite retained-object lifetime and physical storage lifetime
are separate. No final deletion, content publication, physical reclaim or client handle
rights follow from these foundations. Directory/alias counts are internal, not finalized
POSIX directory nlink. Global addressability is not authority to access an object.

## Recommended closure disposition, requiring future authorization

| Deferred work | Proposed destination | Prerequisites and stop gate |
| --- | --- | --- |
| S1-6B cross-volume relationships, junctions, shared roots and namespace views | Stage 2 volume management | Define logical volume administration/ownership, access views, foreign references, holds/charging/retirement, cycle bounds and same-group atomicity. Storage policies may constrain placement without changing logical identities. No cross-independent-cluster transaction claim. |
| S1-8A authenticated external service implementation | Deferred until volume, content and client contracts exist | Security, principal authorization, policy revisions and fencing requirements continue to constrain earlier design. Private administrative UID is not a client principal. Do not expose affected operations before these prerequisites. |
| S1-9 legacy transition | Separate conditional workstream | Fresh isolated development is approved; preserve all legacy datasets. Read-only actual provenance classification first, then separately approved import/migration or preservation. Never invent lost di/dp aliases or reset IDs. |
| S1-10A/B Hi-Command and Linux VFS integration | Stage 4 | Versioned composite-to-local-u64 mapping, view/cache/remount/open-handle contracts and client wire capacity; no truncation. Review original uncommitted client work separately. |
| Nonempty content, immutable manifests and version heads | Separate content contracts before writable clients | Durable fragment receipts, placement authority, immutable content enforcement and atomic reachability publication; old WBL/MCL paths are not proof. |
| Handles/pins/leases, snapshots/versions and final reclamation | Separate lifetime/retention work | Durable fencing and complete authoritative reachability before final deletion. Zero aliases and Raft checkpoints do not establish reclamation safety. |

These deferrals are safe for the deliberately limited private administrative foundation:
empty ordinary content, no external access/handles and indefinite retention. They are
unsafe shortcuts for mounted or production operation. No missing feature is inferred as
implemented, and no foundational namespace correctness defect requiring those features
was found in this acceptance. Stage 2 should begin with a reviewed volume/ownership/view
contract and explicit bounded implementation authorization, not immediately enable foreign
mutations or storage policy code.

## Permanent milestone policy and preservation

Use local-only stage1-development in `/home/ktrotman/Documents/source/hiveFS-stage1`,
no upstream/publication. Preserve original worktree, main, historical branches, annotated
milestone tags and remote refs. Owner-published hist-prod-stage-0 and stage0-complete
remain immutable. The owner controls acceptance promotion: verify preserved Stage 0,
promote accepted Stage 1 into main, create hist-prod-stage-1 and annotated stage1-complete,
then explicitly authorize preparation of local stage2-development. This acceptance does
none of those actions. Archived earlier proposed naming is historical, not rewritten.

Every later schema/operation must include portable commands/results, transactional
preconditions, actual Raft recovery, graph/checkpoint support and capability protection
before writers. Run [test-stage1](tests/README.md) normal and strict sanitizer plus new
specific tests. Do not duplicate the allocator, transaction engine, KV persistence,
checkpoint transport or client mapping; avoid cosmetic rewrites. Production remains
blocked by the readiness backlog.
