"""Fail closed when a new raw persistence sink or opcode escapes the inventory."""
from pathlib import Path
import re
root=Path(__file__).resolve().parents[2]
raw_sql=re.compile(r'\bmysql_(?:query|real_query|real_connect|commit|rollback|stmt_execute)\s*\(')
raw_kv=re.compile(r'\brocksdb_(?:put|delete|write|merge)\s*\(')
for directory in ('guard','common'):
    for source in (root/directory).glob('*.c'):
        text=source.read_text()
        assert not raw_sql.search(text) or source.name=='hive_common_sql_policy.c',source
        assert not raw_kv.search(text) or source.name in ('hive_guard_kv.c','hive_guard_txn.c','hive_guard_snapshot_store.c'),source
codec=(root/'guard/hive_guard_raft_opcodes.def').read_text()
policy=(root/'guard/hive_guard_mutations.def').read_text()
ops=set(re.findall(r'^HG_RAFT_OPCODE\((\w+),',codec,re.M))
classified=re.findall(r'^HG_MUTATION\((\w+),',policy,re.M)
assert len(classified)==len(set(classified)) and set(classified)==ops
schema=(root/'guard/sql/make_hive.sql').read_text()
inventory=(root/'guard/MUTATION_INVENTORY.md').read_text()
for name in re.findall(r'CREATE TABLE IF NOT EXISTS\s+(\w+)',schema):
    assert name in inventory,name
assert 'No arbitrary-key transaction API' in inventory
print('PASS raw SQL/KV sink accounting, every opcode classified and every declared SQL table inventoried')

# Pin every raw RocksDB write to its reviewed owning function, not just a file.
for filename,allowed in {
    'hive_guard_kv.c':{'hg_kv_legacy_commit','hg_kv_alloc_estripe_id','hg_kv_put_estripe_chunk','get_next_auto_increment_id'},
    'hive_guard_txn.c':{'persist'},
    'hive_guard_snapshot_store.c':{'hg_snapshot_install'},
}.items():
    source=(root/'guard'/filename).read_text()
    definitions=list(re.finditer(r'(?m)^(?:static\s+)?(?:inline\s+)?(?:[A-Za-z_]\w*\s+)+\**([A-Za-z_]\w*)\s*\([^;{}]*\)\s*\{',source))
    owners=set()
    for sink in raw_kv.finditer(source):
        prior=[definition for definition in definitions if definition.start()<sink.start()]
        assert prior,(filename,sink.start())
        owners.add(prior[-1].group(1))
    assert owners==allowed,(filename,owners,allowed)
print('PASS every raw RocksDB write remains in its reviewed transactional or local/legacy-fenced owner')

# S1-3A permits precisely two typed root/volume operations, not legacy inode writes.
for opcode,owner in [('FS_BOOTSTRAP','FILESYSTEM_BOOTSTRAP'),('FS_CREATE_VOLUME','FILESYSTEM_VOLUME')]:
    assert f'HG_MUTATION({opcode}, {owner}, 1)' in policy
    assert opcode in inventory
assert 'return k[0] &&' in (root/'guard/hive_guard_txn.c').read_text()
assert 'hg_meta_txn_fs_create' in (root/'guard/hive_guard_fs_volume.c').read_text()
print('PASS typed filesystem bootstrap/volume classification and generic NUL-key guard preserved')

assert 'HG_MUTATION(FS_CREATE_OBJECT, FILESYSTEM_CREATE, 1)' in policy
assert 'FS_CREATE_OBJECT' in inventory
assert 'hg_meta_txn_fs_create_child' in (root/'guard/hive_guard_fs_create.c').read_text()
assert 'return k[0] &&' in (root/'guard/hive_guard_txn.c').read_text()
print('PASS ordinary create classified, specialized child/parent staging and generic NUL-key fence retained')

for opcode,owner in [('FS_CREATE_SPECIAL','FILESYSTEM_CREATE_SPECIAL'),('FS_SETATTR','FILESYSTEM_ATTRIBUTES')]:
    assert f'HG_MUTATION({opcode}, {owner}, 1)' in policy and opcode in inventory
assert 'hg_meta_txn_fs_setattr' in (root/'guard/hive_guard_txn.c').read_text()
print('PASS special creation and attribute-only staging classified; raw write ownership and generic key fences unchanged')

for opcode in ('FS_LINK','FS_RENAME'):
    assert f'HG_MUTATION({opcode}, FILESYSTEM_NAMESPACE, 1)' in policy and opcode in inventory
assert 'hg_fs_namespace_prepare(tx,cmd,plan)' in (root/'guard/hive_guard_txn.c').read_text()
print('PASS complete link/rename classification and engine-owned plan; no standalone deletion or new raw write owner')

for opcode in ('FS_UNLINK','FS_RMDIR','FS_RENAME_REPLACE'):
    assert f'HG_MUTATION({opcode}, FILESYSTEM_NAMESPACE, 1)' in policy and opcode in inventory
assert 'hg_fs_namespace_prepare(tx,cmd,plan)' in (root/'guard/hive_guard_txn.c').read_text()
print('PASS retained removal/replacement complete-command classification and unchanged raw write fences')
