"""Actual ordinary creation through installed real libraft/RocksDB processes."""
import json
import os
import shutil
import socket
import struct
import subprocess
import unittest
from threading import Event
from concurrent.futures import ThreadPoolExecutor
from unittest.mock import patch
import test_raft_integration as single
import test_cluster_integration as cluster

OLD=os.environ['HG_S15A_BINARY']
INSPECT=os.environ['HG_FS_CREATE_INSPECT']
TIME=dict(created_seconds=3,created_nanoseconds=4)
MAX=(1<<64)-1

def request(identity,parent,name,kind='file',**attrs):
    return dict(op='fs_create',request_id=identity,parent_origin_volume_id=parent[0],parent_inode_id=parent[1],
        name_hex=name.hex(),type=kind,**(TIME|attrs))
def inspect(path,cluster_id):
    p=subprocess.run([INSPECT,str(path),str(cluster_id)],capture_output=True,timeout=20)
    if p.returncode:raise AssertionError(p.stderr.decode())
    return json.loads(p.stdout)

class SingleCreate(single.RealRaft):
    def boot(self):
        result=self.rpc('fs_bootstrap',request_id='boot',mode=0o2775,uid=56,gid=57,created_seconds=1,created_nanoseconds=2)
        self.assertEqual(result['outcome'],0);return (result['volume_id'],11)
    def create(self,identity,parent,name,kind='file',**attrs):return self.rpc(**request(identity,parent,name,kind,**attrs))
    def good(self,result):
        self.assertEqual((result['status'],result.get('outcome')),(0,0),result);self.assertGreaterEqual(result['oid']['inode_id'],12);return (result['oid']['origin_volume_id'],result['oid']['inode_id'])
    def inode(self,oid):
        result=self.rpc('fs_object_get',origin_volume_id=oid[0],inode_id=oid[1]);self.assertEqual(result['status'],0,result);return result['inode']
    def child(self,parent,name):return self.rpc('fs_child_get',parent_origin_volume_id=parent[0],parent_inode_id=parent[1],name_hex=name.hex())
    def page(self,parent,**fields):return self.rpc('fs_dir_list',parent_origin_volume_id=parent[0],parent_inode_id=parent[1],**fields)
    def checkpoint(self):
        response=self.rpc('raft_checkpoint');self.assertEqual(response['status'],0)
        import time
        until=time.monotonic()+12
        while time.monotonic()<until:
            if self.rpc('raft_status')['snapshot_index']>=response['index']:return
            time.sleep(.03)
        self.fail('no durable checkpoint')
    def test_actual_files_directories_nested_unattached_and_attributes(self):
        self.start(initialize=True);root=self.boot()
        volume=self.rpc('fs_volume_create',request_id='extra',created_seconds=1,created_nanoseconds=2);self.assertEqual(volume['outcome'],0)
        other=(volume['volume_id'],11)
        file=self.good(self.create('file',root,b'a',expected_parent_generation=1));self.assertEqual(file,(1,12))
        inode=self.inode(file);self.assertEqual((inode['type'],inode['content'],inode['size'],inode['generation'],inode['ordinary_links'],inode['parent'],inode['mode'],inode['uid'],inode['gid']),(1,1,0,1,1,None,0o644,0,0))
        self.assertEqual(inode['atime'],dict(seconds=3,nanoseconds=4));self.assertEqual(inode['atime'],inode['mtime']);self.assertEqual(inode['ctime'],inode['mtime'])
        directory=self.good(self.create('dir',root,b'dir','directory'));self.assertEqual(directory,(1,13))
        nested=self.good(self.create('nested',directory,b'nested','directory'));leaf=self.good(self.create('leaf',nested,b'leaf'))
        self.assertEqual(self.inode(directory)['parent'],dict(origin_volume_id=1,inode_id=11));self.assertEqual(self.inode(directory)['ordinary_links'],1)
        self.assertEqual(self.inode(directory)['subdirectories'],1);self.assertEqual(self.inode(nested)['subdirectories'],0)
        parent=self.inode(root);self.assertEqual((parent['generation'],parent['subdirectories'],parent['ordinary_links'],parent['mode'],parent['uid'],parent['gid']),(3,1,0,0o2775,56,57))
        self.assertEqual(parent['atime'],dict(seconds=1,nanoseconds=2));self.assertEqual(parent['mtime'],dict(seconds=3,nanoseconds=4))
        peer=self.good(self.create('other-file',other,b'a',mode=0o4700,uid=(1<<32)-1,gid=(1<<32)-1,created_seconds=-(1<<63),created_nanoseconds=999999999));self.assertEqual(peer,(2,12));self.assertNotEqual(self.inode(peer)['oid'],self.inode(file)['oid'])
        self.assertEqual((self.inode(peer)['mode'],self.inode(peer)['uid'],self.inode(peer)['gid'],self.inode(peer)['ctime']),(0o4700,(1<<32)-1,(1<<32)-1,dict(seconds=-(1<<63),nanoseconds=999999999)))
        self.assertEqual(self.child(root,b'a')['inode']['oid'],self.inode(file)['oid'])
        self.assertEqual(self.child(nested,b'leaf')['inode']['oid'],self.inode(leaf)['oid'])
        self.assertEqual([bytes.fromhex(e['name_hex']) for e in self.page(root)['entries']],[b'a',b'dir'])
        self.stop();self.assertEqual(inspect(self.data/'hive_kv',73),dict(inodes=7,dentries=5,aliases=5,physical_records=0))
    def test_preconditions_retry_and_cursor_invalidation(self):
        self.start(initialize=True)
        self.assertEqual(self.create('early',(1,11),b'x')['outcome'],65538);root=self.boot()
        first=self.create('first',root,b'a',expected_parent_generation=1);self.good(first);self.good(self.create('second',root,b'b'))
        page=self.page(root,limit=1);self.assertTrue(page['has_more']);before=self.inode(root)
        for identity,parent,name,attrs,outcome in [('origin',(99,11),b'x',{},65539),('parent',(1,99),b'x',{},65540),
            ('not-directory',(1,12),b'x',{},65541),('stale',root,b'x',{'expected_parent_generation':2},65542),('exists',root,b'a',{},65545)]:
            result=self.create(identity,parent,name,**attrs);self.assertEqual(result['outcome'],outcome,result)
        self.assertEqual(self.inode(root),before);self.assertEqual(self.page(root,cursor=page['cursor'])['status'],0)
        retry=self.create('first',root,b'a',expected_parent_generation=1);self.assertTrue(retry['replayed']);self.assertEqual(retry['oid'],first['oid']);self.assertEqual(retry['parent_generation'],2)
        self.assertEqual(self.create('first',root,b'z',expected_parent_generation=1)['outcome'],6)
        self.assertEqual(self.create('first',root,b'a','directory',expected_parent_generation=1)['outcome'],6)
        self.assertEqual(self.inode(root),before)
        fresh=self.create('fresh',root,b'c',expected_parent_generation=3);self.assertEqual(self.good(fresh),(1,14))
        self.assertEqual(self.page(root,cursor=page['cursor'])['status'],-116)
        self.assertEqual(self.create('early',(1,11),b'x')['outcome'],65538);self.stop()
    def test_raw_max_names_paging_and_unchanged_mutation_fences(self):
        with patch.object(single,'BINARY',os.environ['NORMAL_HIVE_GUARD_BINARY']):self.start(initialize=True)
        root=self.boot()
        names=[b'Z',b'a',b'a\x01',b'aa',b'a\x80',b'\x80',b'\xff'*255]+[f'name-{i}'.encode() for i in range(10)]
        for i,name in enumerate(names):self.good(self.create(f'raw-{i}',root,name))
        seen=[];cursor=''
        while True:
            page=self.page(root,cursor=cursor);self.assertEqual(page['status'],0);self.assertLessEqual(len(page['entries']),8)
            seen.extend(bytes.fromhex(e['name_hex']) for e in page['entries'])
            if not page['has_more']:break
            cursor=page['cursor']
        self.assertEqual(seen,sorted(names));self.assertEqual(self.child(root,b'\xff'*255)['status'],0)
        before=self.rpc('metadata_digest')
        for name in (b'',b'.',b'..',b'/',b'a/b',b'\0',b'x'*256):self.assertNotEqual(self.create('invalid',root,name)['status'],0)
        for attrs in (dict(type='symlink'),dict(inode_id=11),dict(child_inode_id=11),dict(origin_volume_id=2),dict(overwrite=True),dict(expected_parent_generation=0),dict(mode=0o100644),dict(uid=1<<32)):
            data=request('invalid',root,b'unused');data.update(attrs);self.assertNotEqual(self.rpc(**data)['status'],0,attrs)
        for op in ('rename','hard_link','unlink','rmdir','write','truncate','junction','raw_put','allocation_fixture'):
            self.assertEqual(self.rpc(op)['status'],-95,op)
        self.assertEqual(self.rpc('metadata_digest'),before);self.stop()
    def test_allocation_gaps_unsigned_max_and_exhaustion(self):
        self.start(initialize=True);root=self.boot()
        reserved=self.rpc('allocation_fixture',request_id='gap',kind=2,volume=1,count=9);self.assertEqual(reserved['first'],12)
        first=self.create('after-gap',root,b'a');self.assertEqual(self.good(first),(1,21))
        self.assertEqual(self.rpc('allocation_fixture',request_id='rest',kind=2,volume=1,count=MAX-22)['first'],22)
        self.assertEqual(self.good(self.create('last',root,b'last')),(1,MAX))
        parent=self.inode(root);self.assertEqual(self.create('full',root,b'full')['outcome'],4);self.assertEqual(self.inode(root),parent)
        self.stop(crash=True);self.start();self.assertTrue(self.create('full',root,b'full')['replayed']);self.assertEqual(self.inode((1,MAX))['oid']['inode_id'],MAX);self.stop()
    def test_crashes_and_uncertain_writes_keep_complete_ordinary_objects(self):
        self.start(initialize=True);root=self.boot();self.stop();flag=self.root/'kill-create'
        phases=('before_proposal','log_before_persist','log_persisted_before_commit','committed_before_apply','before_rocksdb','rocksdb_applied','before_response','response_sent')
        for i,phase in enumerate(phases):
            self.start(fault={'HG_TEST_CRASH_PHASE_FILE':str(flag)});flag.write_text(phase)
            try:self.create(f'crash-{i}',root,f'n{i}'.encode(),'directory' if i%2 else 'file')
            except (EOFError,OSError):pass
            self.assertEqual(self.process.wait(timeout=12),-9,phase);flag.unlink();self.start()
            self.good(self.create(f'crash-{i}',root,f'n{i}'.encode(),'directory' if i%2 else 'file'));self.stop()
        for failure in ('before','after'):
            self.start(fault={'HG_TEST_WRITE_FAILURE':failure})
            with self.assertRaises((EOFError,OSError)):self.create('fault-'+failure,root,failure.encode())
            self.assertEqual(self.process.wait(timeout=12),74);self.start();retry=self.create('fault-'+failure,root,failure.encode());self.good(retry);self.assertTrue(retry['replayed']);self.stop()
        state=inspect(self.data/'hive_kv',73);self.assertEqual((state['inodes'],state['dentries'],state['aliases']),(11,10,10))
    def test_full_history_replay_old_binary_refusal_and_upgrade(self):
        with patch.object(single,'BINARY',OLD):self.start(initialize=True);root=self.boot();self.stop()
        empty=self.root/'pre-ordinary';shutil.copytree(self.data/'hive_kv',empty)
        self.start();first=self.create('ordinary',root,b'a');oid=self.good(first);self.stop()
        self.assertFalse(list((self.data/'hive_guard_raft').glob('snapshot-*')))
        refused=subprocess.run([OLD,f'--config={self.path}'],capture_output=True,timeout=10);self.assertNotEqual(refused.returncode,0);self.assertIn(b'unsupported command',refused.stderr)
        shutil.rmtree(self.data/'hive_kv');shutil.copytree(empty,self.data/'hive_kv')
        self.start();self.assertEqual(self.inode(oid)['oid']['inode_id'],12);self.assertTrue(self.create('ordinary',root,b'a')['replayed']);self.checkpoint();self.stop()
        refused=subprocess.run([OLD,f'--config={self.path}'],capture_output=True,timeout=10);self.assertNotEqual(refused.returncode,0);self.assertIn(b'recovery refused',refused.stderr)
        self.start();self.assertEqual(self.child(root,b'a')['inode']['oid']['inode_id'],12);self.stop()

for name in vars(single.RealRaft):
    if name.startswith('test_'):setattr(SingleCreate,name,None)

class ClusterCreate(cluster.Cluster):
    count=4
    def create(self,node,identity,parent,name,kind='file',**attrs):return self.rpc(node,**request(identity,parent,name,kind,**attrs))
    def good(self,r):self.assertEqual((r['status'],r.get('outcome')),(0,0),r);return (r['oid']['origin_volume_id'],r['oid']['inode_id'])
    def boot(self,leader):
        r=self.rpc(leader,'fs_bootstrap',request_id='boot',**TIME);self.assertEqual(r['outcome'],0);self.replicated(r['index']);return (r['volume_id'],11)
    def test_concurrent_names_generation_and_partition(self):
        leader=self.start_all();root=self.boot(leader);follower=next(n for n in self.ports if n!=leader)
        self.assertEqual(self.create(follower,'forbidden',root,b'x')['status'],-11)
        with ThreadPoolExecutor(max_workers=8) as pool:race=list(pool.map(lambda i:self.create(leader,f'race-{i}',root,b'same'),range(12)))
        self.assertEqual(sum(r['outcome']==0 for r in race),1);self.assertTrue(all(r['outcome'] in (0,65545) for r in race));self.assertEqual(self.good(next(r for r in race if not r['outcome'])),(1,12))
        reading=Event();finished=Event()
        def concurrent_reads():
            reading.set();count=0
            while not finished.is_set() or count<2:
                child=self.rpc(leader,'fs_child_get',parent_origin_volume_id=1,parent_inode_id=11,name_hex=b'same'.hex())
                self.assertEqual(child['status'],0,child);self.assertEqual(child['inode']['oid'],dict(origin_volume_id=1,inode_id=12))
                page=self.rpc(leader,'fs_dir_list',parent_origin_volume_id=1,parent_inode_id=11)
                self.assertEqual(page['status'],0,page);self.assertLessEqual(len(page['entries']),8)
                names=[bytes.fromhex(e['name_hex']) for e in page['entries']];self.assertEqual(names,sorted(set(names)))
                count+=1
            return count
        with ThreadPoolExecutor(max_workers=9) as pool:
            reader=pool.submit(concurrent_reads);self.assertTrue(reading.wait(5))
            try:distinct=list(pool.map(lambda i:self.create(leader,f'distinct-{i}',root,f'n{i:02}'.encode()),range(20)))
            finally:finished.set()
            self.assertGreaterEqual(reader.result(timeout=12),2)
        for r in distinct:self.good(r)
        self.assertEqual(sorted(r['oid']['inode_id'] for r in distinct),list(range(13,33)));self.replicated(max(r['index'] for r in distinct))
        self.network.isolate([leader])
        with ThreadPoolExecutor(max_workers=2) as pool:
            minority=pool.submit(self.create,leader,'partition',root,b'loser');new=self.leader(exclude=[leader]);winner=self.create(new,'partition',root,b'winner');self.good(winner)
            self.assertNotEqual(minority.result(timeout=8)['status'],0)
        self.network.isolate([]);self.replicated(winner['index']);self.assertTrue(self.create(new,'partition',root,b'winner')['replayed']);self.assertEqual(self.create(new,'partition',root,b'loser')['outcome'],6)
        for node in self.ports:self.stop(node)
        for node in self.ports:self.assertEqual(inspect(self.root/f'n{node}'/'hive_kv',117)['dentries'],22)
    def test_committed_unapplied_leader_death_and_lagging_member_checkpoint(self):
        leader=self.start_all(faults=True);root=self.boot(leader);flag=self.root/f'crash-{leader}';flag.write_text('committed_before_apply')
        with self.assertRaises((EOFError,OSError)):self.create(leader,'committed',root,b'committed','directory')
        self.assertEqual(self.processes[leader].wait(timeout=12),-9);flag.unlink();replacement=self.leader(exclude=[leader])
        retry=self.create(replacement,'committed',root,b'committed','directory');directory=self.good(retry);self.assertTrue(retry['replayed']);self.launch(leader);self.replicated(retry['index'])
        handles={}
        for node in self.ports:
            handles[node]=self.rpc(node,'fragment_allocate')['fragment_id'];data=f'local-{node}'.encode()
            with socket.create_connection(('127.0.0.1',self.ports[node][1])) as peer:peer.sendall(struct.pack('!IIQI',node,0,handles[node],len(data))+data)
            self.wait(lambda:self.fragment_fetch(node,handles[node])==data,'physical data')
        victim=next(n for n in (1,2,3) if n!=replacement);self.stop(victim,crash=True);self.stop(4,crash=True)
        for i in range(140):last=self.create(replacement,f'checkpoint-{i}',directory,f'e{i:03}'.encode());self.good(last)
        request_=self.rpc(replacement,'raft_checkpoint');self.assertEqual(request_['status'],0)
        self.wait(lambda:self.rpc(replacement,'raft_status')['snapshot_index']>=request_['index'],'durable ordinary checkpoint')
        self.launch(victim);self.launch(4);self.replicated(last['index']);self.wait(lambda:all(self.rpc(n,'raft_status')['snapshot_index']>=last['index'] for n in (victim,4)),'voter/learner ordinary restore')
        for node in self.ports:
            self.assertEqual(self.fragment_fetch(node,handles[node]),f'local-{node}'.encode());self.assertEqual(self.rpc(node,'fragment_allocate')['fragment_id'],handles[node]+1)
            self.stop(node)
        for node in self.ports:self.launch(node)
        leader=self.leader();self.replicated(last['index']);self.assertTrue(self.create(leader,'committed',root,b'committed','directory')['replayed'])
        self.assertEqual(self.rpc(leader,'fs_child_get',parent_origin_volume_id=directory[0],parent_inode_id=directory[1],name_hex=b'e139'.hex())['status'],0)
        for node in self.ports:self.stop(node)
        for node in self.ports:
            state=inspect(self.root/f'n{node}'/'hive_kv',117);self.assertEqual((state['inodes'],state['dentries'],state['aliases']),(142,141,141))
    def test_actual_s15a_peer_isolation_and_same_store_upgrade(self):
        self.launch(1,initialize=True);self.launch(2,initialize=True)
        with patch.object(cluster,'BINARY',OLD):self.launch(3,initialize=True)
        self.launch(4,initialize=True);leader=self.leader(exclude=[3])
        # Old voter cannot participate, so compare only current members until upgrade.
        r=self.rpc(leader,'fs_bootstrap',request_id='boot',**TIME);self.assertEqual(r['outcome'],0);root=(r['volume_id'],11)
        created=self.create(leader,'ordinary',root,b'a');self.good(created);self.replicated(created['index'],nodes=[1,2,4])
        self.wait(lambda:self.rpc(3,'raft_status'),'old diagnostic endpoint');self.assertFalse(self.rpc(3,'raft_status')['ready'])
        self.stop(3);self.launch(3);self.replicated(created['index'])

for name in vars(cluster.Cluster):
    if name.startswith('test_'):setattr(ClusterCreate,name,None)
if __name__=='__main__':unittest.main(verbosity=2)
