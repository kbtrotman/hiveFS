"""Acceptance-only source/format ownership qualification, no store opened."""
from pathlib import Path
import hashlib,json,re,subprocess,runpy
root=Path(__file__).resolve().parents[3];guard=root/'hive/guard';base='2edaf1120799fa353e123abb8be26e2c0b2018ea'
# Acceptance changes tests/docs/build entry points, not accepted runtime semantics.
paths=subprocess.check_output(['git','-C',str(root),'ls-tree','-r','--name-only',base,'hive/guard','hive/common','linux_lkm/hifs_shared_defs.h'],text=True).splitlines()
reviewed=[]
for name in paths:
 p=Path(name)
 if p.parent.as_posix() not in ('hive/guard','hive/common') and name!='linux_lkm/hifs_shared_defs.h':continue
 if p.suffix not in ('.c','.h','.def'):continue
 accepted=subprocess.check_output(['git','-C',str(root),'show',base+':'+name]);actual=(root/name).read_bytes();assert actual==accepted,name;reviewed.append(name)
print('PASS accepted runtime source byte preservation:',len(reviewed),'files against',base)
runpy.run_path(str(guard/'tests/test_mutation_audit.py'),run_name='__main__')
registry=(guard/'PROTOCOL_FORMAT_REGISTRY.md').read_text()
for magic,file in [('HGRP','hive_guard_raft_transport.c'),('HGRC','hive_guard_raft_codec.c'),('HGCM','hive_guard_cluster.c'),('HGRS','hive_guard_snapshot_store.c'),('HGFS','hive_guard_fs_codec.c'),('HGFR','hive_guard_fs_codec.c'),('HGAC','hive_guard_allocation.c'),('HGCT','hive_guard_txn.c'),('HGTM','hive_guard_txn.c'),('HGAP','hive_guard_txn.c'),('HGTR','hive_guard_txn.c'),('HGSV','hive_guard_metadata.c'),('HGVR','hive_guard_fs_volume.c'),('HGOR','hive_guard_fs_create.c'),('HGAT','hive_guard_fs_create.c'),('HGNS','hive_guard_fs_namespace.c'),('HGLR','hive_guard_fs_namespace.c'),('HGAR','hive_guard_allocation.c'),('HGFC','hive_guard_fs_read.c'),('HGAF','hive_guard_consensus.c')]:
 source=(guard/file).read_text(); compact=re.sub(r"[\s,'{}]",'',source)
 assert magic in registry and (magic in source or magic in compact),(magic,file)
assert r'HGRP\0\12\0\0' in (guard/'hive_guard_raft_transport.c').read_text()
assert r'HGRS\0\7\0\0' in (guard/'hive_guard_snapshot_store.c').read_text()
ops=re.findall(r'HG_RAFT_OPCODE\((\w+), (\d+)\)',(guard/'hive_guard_raft_opcodes.def').read_text());assert len(ops)==46 and len({x[1] for x in ops})==46
print('PASS centralized magic/version registry and all46 unique authoritative opcode definitions; no protocol bytes changed')
for package,version in [('raft','0.22.1'),('libuv','1.48.0'),('rocksdb','8.9.1')]:
 actual=subprocess.check_output(['pkg-config','--modversion',package],text=True).strip();assert actual==version,(package,actual,version)
 libdir=Path(subprocess.check_output(['pkg-config','--variable=libdir',package],text=True).strip());name={'raft':'libraft.so.0','libuv':'libuv.so.1','rocksdb':'librocksdb.so'}[package];path=(libdir/name).resolve();assert path.is_file(),path
 print('DEPENDENCY',package,actual,str(path),'sha256='+hashlib.sha256(path.read_bytes()).hexdigest())
print('PASS actual installed dependency versions/artifact hashes; future backend upgrades require requalification')
