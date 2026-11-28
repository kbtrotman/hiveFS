# S1-1: legacy compatibility and migration assessment

Documentation only, based on committed source `939e965b`. No SQL server, cache image,
RocksDB dataset or journal was opened, migrated, reset or discarded. The repository
does not prove which real datasets exist or whether they require preservation.
Owner decisions D02/D12/D14 in [S1_1_REVIEW.md](S1_1_REVIEW.md) are prerequisites to
migration tooling, which requires separate authorization.

S1-2A disposition: D12 now approves **fresh isolated development datasets while
preserving all legacy datasets**. This supersedes the previously undecided development
choice below; no automatic migration, adoption, reset or destruction is permitted.
The new codec module creates/opens no datasets; its Stage 0 regressions use only
fresh isolated test stores. Existing data value/provenance and any future
selective/full migration remain separate owner decisions and authorization.

## What the source can and cannot establish

[FILESYSTEM_METADATA_INVENTORY.md](FILESYSTEM_METADATA_INVENTORY.md) describes layouts,
callers and fences. Managed Stage 0 controls/settings already have their own supported
restart/checkpoint path; leave their formats and history intact. Legacy native records,
SQL rows, cache images and WBL/MCL intent are different sources, not interchangeable
replicas of one proven namespace. A source function writing a record does not prove
it was committed with its directory/reference partners or that a live dataset uses
that schema. No source can prove an overwritten name or original ownership domain
from a hash or current filename alone.

| Source evidence, if available under a separately authorized read-only export | Conditional reconstruction | Missing/ambiguous information and required proof |
| --- | --- | --- |
| su/rd + volume table | Candidate volume summary and root inode number | Supplied/access volume is not proven origin allocation domain; root 11 presence and ownership need cross-check; no complete bootstrap transaction |
| iw keyed by volume/inode | Candidate numeric inode, type/mode/attributes and fingerprint ring | Native ABI/endianness and key vs embedded i_ino must agree; two legacy link fields are not alias proofs; owner widths/times may already be truncated |
| ip -> in with sb/vr/vp graph | Candidate numeric fields and immutable-object references | Verify every pointer target, header type/version, numeric volume/inode, epoch and hash construction. Object32 and hdr.volume_id[32] are not numeric volume IDs or stable inode UUIDs |
| di(volume,inode) | At most the last surviving dentry per inode | Earlier aliases overwritten; i_name and link count cannot recover missing parent/name pairs |
| dp(volume,parent,name_hash) | Surviving full native dentry may preserve aliases lost from di | Same shape stores object pointers. Known ABI length plus pointer/type/provenance validation may classify candidates; length alone across unknown versions is insufficient. Hash collisions overwrite candidates; full name and hash/key checks required |
| de object records | Additional historical name/parent/target candidates | May be unreachable/stale versions. Never treat every old object as a live dentry; need a trusted head/root/version selection rule |
| SQL volume_dentries | Multiple rows may preserve aliases of one (volume,inode) | No unique parent/name rule in source DDL; duplicate/conflicting rows possible. SQL surrogate is a row ID, not inode identity. Reconcile direct rows, not lossy/multiplying GUI joins |
| SQL volume_inodes/xattrs/root rows | Candidate composites, owners, attributes, roots and xattrs | inode and i_ino can disagree; actual deployed schema/foreign keys must be inspected; ownership may differ from C KV stores |
| mb/map or version records | Candidate per-inode content/placement generation links | Need a complete selected manifest/head and logical offset semantics. vb omits inode; block_no may be a volume/cache block, not a per-file offset |
| vif/embedded fingerprints/h2/es | Candidate full hashes, algorithms and fragment handles | Fingerprint ring is not necessarily a complete manifest; reference counters are not reachability proof; cannot infer old versions/open pins from current rows |
| SQL BINARY(16) hashes | Only stored 16 bytes | Cannot reconstruct 32-byte CAS IDs from a truncated digest alone. Require trusted full digest or original bytes and independently approved hash migration; never zero-pad and label SHA-256 |
| SipHash fallback records | Distinct algorithm and at most 128 computed bits | Mount-local keys/tail initialization may differ. Do not import as deterministic SHA-256 or infer content equivalence |
| WBL/MCL and segmentation text UUIDs | Recovery-intent clues and operation correlation | Not proof of Raft commitment; some indexes omit volume and changes can be partial/coalesced. Need generation/origin/completeness evidence, not blind replay |
| Local native cache image | Candidate dirty data and local VFS/cache mapping | Client-local ID allocation is not backend identity authority; committed overrun/geometry limitations and pending unaccepted format-v2 work differ. Explicit client recovery contract required |
| Existing HGAC and legacy counters | Typed counters give their governed high-water/policy; legacy decimal counter gives one old scalar | Absence or observed maximum does not prove no external IDs/outstanding reservations/imported volumes. No reset/adoption by scanning guesses |
| SQL UI/host map/export rows | Candidate presentation relationships | Must distinguish view mounts from real directory parents; policy/target/root and principal ownership are unresolved |
| SQL snapshots/old metadata objects | Candidate retention declarations or historical blobs | SQL dumps are not filesystem snapshot trees; no evidence that all version/CAS reachability was recorded. Do not discard uncertain retained objects |

## Preserve identities and hard links where evidence is sufficient

A reliable old `(volume,inode)` can map to exactly one new composite with the same
numbers only after proving that volume is the object's origin and that its allocation
domain is governed without conflicts. The mapping must be stable across migration
restarts and shared by every name/reference to that object. All aliases of one old
identity reference the same new identity. Different logical objects do not merge
because contents match. A directory uses its inode identity, not its SQL dentry row
surrogate or metadata hash.

If a foreign alias's origin was never recorded, the enclosing access volume alone
cannot decide it. Compare trusted creation/allocation evidence or require owner
resolution. Re-keying IDs to resolve a collision changes persistent identity and
requires explicit migration/lineage approval; it is not a transparent move. Existing
s_uuid[16] values are volume/cache metadata, not a missing independent inode-ID map.

For dp, classify using frozen producer schema/ABI evidence and validate name bytes,
parent, child, volume and any referenced de object. Enumerate all surviving primary
name records and compare their inode alias groups. di can be a consistency check but
not the alias catalog. If two trustworthy sources disagree, preserve both exports
and stop that object's import; do not use timestamps as an unapproved winner rule.
Unrecoverable missing aliases must be reported explicitly. Exporting link count 3
with only one verified name does not authorize inventing two names or lowering count.

## Counter/high-water and physical evidence

Future adoption must account for every preserved object, reserved/special ID, retired
ID, durable reservation result and externally allocated volume in the governed domain.
Preserve numeric zero cache volume and root/reserved conventions. Establish a high-water
strictly covering all consumed IDs, without overflow, before new allocations are allowed.
Stage 0 counter bounds and monotonic recovery cannot be weakened for migration.
Do not decrement counters, reclaim unused ranges or infer safety from an empty HGAC key.
A database-global signed long long is not an origin-scoped u64 allocator.

Preserve original CAS/manifest/placement bytes and algorithms wherever identity is
proven. Do not rehash existing objects as an incidental namespace conversion. Missing
full hashes, fragments or manifests need a separate data-recovery/publication decision.
Never delete physical fragments because their legacy namespace import failed. A copied
KV record is not proof of durable receiver acknowledgments or correct 4+2 placement.

## Alternatives for owner approval (D12)

| Alternative | Appropriate when | Cost/risk and gate |
| --- | --- | --- |
| Fresh, isolated namespace with no legacy adoption | Owner explicitly identifies old datasets as disposable experiments or chooses to keep them separately offline | Smallest development path; initialize only new approved locations/domains, preserve old data, no automatic cleanup/reset and no claim of cross-cluster uniqueness |
| Read-only legacy preservation plus explicit selective import | Some objects/trees are valuable and their relationships can be proven | Requires frozen exports, stable mapping and per-object conflict report; unresolved objects stay unmodified/quarantined |
| Complete restartable migration | Owner requires complete preservation and evidence is sufficient | Largest work: schemas/ABIs, aliases, version/CAS graph, policies, counters and cutover all need verification. Stop if relationships are missing; do not promise recovery from insufficient data |

Recommendation: decide dataset ownership/value first; do not build a full production
migration only because experimental scaffolding exists. Prefer fresh isolated test
namespace development while leaving uncertain legacy data preserved, if explicitly
approved. That is not authority to discard old stores. No alternative was selected/executed by S1-1. S1-2A now approves the isolated
development choice only; this task still executes no initialization or migration.

## Required future tooling gates if migration is authorized

1. Owner identifies exact datasets, schema/producer versions, preservation obligations,
   authoritative conflict sources, downtime and rollback requirements. Capture verified
   backups/exports; no online rewrite or opportunistic adoption on daemon startup.
2. Read-only detector classifies keys/layouts, algorithms, roots, identities, aliases,
   retained versions and allocation domains. Record unknown/corrupt/mixed records and
   incomplete provenance. Inspect actual SQL DDL: the repository script has syntax
   fragments and is not proof of a deployed schema.
3. Approve a deterministic stable old-to-new mapping and per-record provenance report.
   Validate graph cycles, duplicate names, parent/child types, link counts, root uniqueness,
   foreign origins, complete manifests, retention references and counter bounds.
4. Write only to a separate migration destination under a reviewed schema and restartable
   progress protocol. Progress and transformed groups must be atomic/idempotent. Do not
   call direct new-record writes into a live Stage 0 store: it would bypass Raft history,
   control receipts, checkpoint classification and store bindings. Offline import/genesis
   requires its own approved history/identity procedure; no fake applied index.
5. Verify identities/alias sets and data/reference reachability against frozen sources,
   including root, snapshots/retained versions and xattrs/policy. Refuse mixed-format writes.
   Interrupted migration restarts from verified progress, never infers success from files.
6. Explicit operator cutover only after verification and recovery drills; retain original
   stores/backups and mapping evidence. Rollback is a reviewed operation, not log reset,
   changed bindings, moved milestone tag or automatic re-bootstrap.

## Questions to the repository owner

- Which actual databases/cache images/SQL exports exist, and which are valuable versus
  intentionally disposable experiments? No live dataset classification has been made.
- Which source is authoritative when native KV, SQL, cache and journals disagree?
- Must all hard links and historical versions/snapshots survive, and is independent
  evidence available for relationships overwritten by di or missing from dp?
- Were volume IDs supplied/imported outside the current Raft group's allocation domain?
  Is cross-cluster import required now, and who controls numeric volume ownership?
- Is fresh isolated development acceptable while all old datasets remain preserved?
- Is full client dirty-data recovery part of a future migration, or separate client work?

These are review questions, not requests to grant automatic migration permission.
[S1_1_REVIEW.md](S1_1_REVIEW.md) separates decisions needed for the first codec stage
from decisions that must remain deferred with their dependent operations disabled.
