"""Actual namespace operations through real independent libraft/RocksDB guards."""
import os,json,subprocess,socket,struct,shutil,time,unittest
from concurrent.futures import ThreadPoolExecutor
from unittest.mock import patch
import test_raft_integration as single
import test_cluster_integration as cluster
def frame(path,op,large=True,**fields):
    with socket.socket(socket.AF_UNIX) as peer:
        peer.settimeout(10);peer.connect(str(path));data=json.dumps(dict(op=op,**fields)).encode()
        peer.sendall(struct.pack('!I',len(data)|(0x80000000 if large else 0))+data)
        return json.loads(single.exact(peer,struct.unpack('!I',single.exact(peer,4))[0]))
def creation(id,parent,name,type='symlink',target=b'../missing',**attrs):
    q=dict(op='fs_create_special',request_id=id,parent_origin_volume_id=parent[0],parent_inode_id=parent[1],name_hex=name.hex(),type=type,**CREATED)
    if type=='symlink':q['target_hex']=target.hex()
    if type in ('character','block'):q.update(device_major=(1<<32)-1,device_minor=0)
    q.update(attrs);return q

def attribute(id,oid,mask,**fields):return dict(op='fs_setattr',request_id=id,origin_volume_id=oid[0],inode_id=oid[1],mask=mask,changed_seconds=3,changed_nanoseconds=4,**fields)

OLD=os.environ['HG_S14B_BINARY'];INSPECT=os.environ['HG_FS_NAMESPACE_INSPECT'];TIME=dict(changed_seconds=3,changed_nanoseconds=4);CREATED=dict(created_seconds=1,created_nanoseconds=2)
def link_request(id,target,parent,name,**fields):return dict(op='fs_link',request_id=id,target_origin_volume_id=target[0],target_inode_id=target[1],parent_origin_volume_id=parent[0],parent_inode_id=parent[1],name_hex=name.hex(),**TIME,**fields)
def rename_request(id,sp,sn,dp,dn,**fields):return dict(op='fs_rename',request_id=id,source_parent_origin_volume_id=sp[0],source_parent_inode_id=sp[1],source_name_hex=sn.hex(),destination_parent_origin_volume_id=dp[0],destination_parent_inode_id=dp[1],destination_name_hex=dn.hex(),**TIME,**fields)
def inspect(path,cluster):
    r=subprocess.run([INSPECT,str(path),str(cluster)],capture_output=True,timeout=25)
    if r.returncode:raise AssertionError(r.stderr.decode())
    return json.loads(r.stdout)
class SingleNamespace(single.RealRaft):
    def boot(self):r=self.rpc('fs_bootstrap',request_id='boot',**CREATED);self.assertEqual(r['outcome'],0);return (r['volume_id'],11)
    def good(self,r):self.assertEqual((r['status'],r.get('outcome')),(0,0),r);return (r['oid']['origin_volume_id'],r['oid']['inode_id'])
    def create(self,id,parent,name,kind='file'):
        if kind in ('file','directory'):r=self.rpc('fs_create',request_id=id,parent_origin_volume_id=parent[0],parent_inode_id=parent[1],name_hex=name.hex(),type=kind,**CREATED)
        else:r=frame(self.sock,**creation(id,parent,name,kind,target=b'\xff'*4095))
        return self.good(r)
    def inode(self,oid):r=self.rpc('fs_object_get',origin_volume_id=oid[0],inode_id=oid[1]);self.assertEqual(r['status'],0,r);return r['inode']
    def child(self,parent,name):return self.rpc('fs_child_get',parent_origin_volume_id=parent[0],parent_inode_id=parent[1],name_hex=name.hex())
    def link(self,id,target,parent,name,**fields):return self.rpc(**link_request(id,target,parent,name,**fields))
    def rename(self,id,sp,sn,dp,dn,**fields):return self.rpc(**rename_request(id,sp,sn,dp,dn,**fields))
    def page(self,parent,**fields):return self.rpc('fs_dir_list',parent_origin_volume_id=parent[0],parent_inode_id=parent[1],**fields)
    def checkpoint(self):
        r=self.rpc('raft_checkpoint');self.assertEqual(r['status'],0);until=time.monotonic()+15
        while time.monotonic()<until:
            if self.rpc('raft_status')['snapshot_index']>=r['index']:return
            time.sleep(.03)
        self.fail('no durable namespace checkpoint')
    def test_all_nondirectory_types_aliases_payloads_moves_and_no_allocation(self):
        self.start(initialize=True);root=self.boot();a=self.create('a',root,b'a','directory');b=self.create('b',root,b'b','directory')
        objects=[self.create(kind,root,kind.encode(),kind) for kind in ('file','symlink','fifo','character','block')]
        self.stop();baseline=inspect(self.data/'hive_kv',73);self.start()
        for n,(kind,target) in enumerate(zip(('file','symlink','fifo','character','block'),objects)):
            before=self.inode(target);one=self.link('l1-'+kind,target,a,kind.encode(),expected_target_generation=1,expected_parent_generation=self.inode(a)['generation']);self.good(one)
            self.good(self.link('l2-'+kind,target,b,kind.encode()));now=self.inode(target);self.assertEqual((now['ordinary_links'],now['generation']),(3,3));self.assertEqual(now['atime'],before['atime']);self.assertEqual(now['mtime'],before['mtime']);self.assertEqual(now['ctime'],dict(seconds=3,nanoseconds=4))
            self.assertTrue(self.link('l2-'+kind,target,b,kind.encode())['replayed']);self.assertEqual(self.link('exists-'+kind,target,b,kind.encode())['outcome'],65545)
            self.good(self.rpc(**attribute('attr-'+kind,target,2,uid=99)))
            for parent in (root,a,b):self.assertEqual(self.child(parent,kind.encode())['inode']['uid'],99)
            raw=bytes([0x80+n])*255
            moved=self.rename('r1-'+kind,root,kind.encode(),a,raw);self.good(moved);self.assertEqual(moved['relationship_generation'],2);self.assertEqual(self.child(root,kind.encode())['status'],-2)
            self.good(self.rename('r2-'+kind,a,raw,b,raw));back=self.rename('r3-'+kind,b,raw,root,kind.encode());self.good(back);self.assertEqual(back['relationship_generation'],4)
            self.assertEqual(self.child(root,kind.encode())['inode']['oid'],before['oid']);self.assertEqual(self.inode(target)['ordinary_links'],3)
            for key in ('type','content','size','parent','device_major','device_minor','target_length'):
                if key in before:self.assertEqual(self.inode(target)[key],before[key])
            if kind=='symlink':self.assertEqual(frame(self.sock,'fs_readlink',origin_volume_id=target[0],inode_id=target[1])['target_hex'],(b'\xff'*4095).hex())
        self.assertEqual((self.inode(root)['subdirectories'],self.inode(a)['subdirectories'],self.inode(b)['subdirectories']),(2,0,0))
        self.stop();after=inspect(self.data/'hive_kv',73);self.assertEqual(after['counter_digest'],baseline['counter_digest']);self.assertEqual(after['physical_digest'],baseline['physical_digest']);self.assertEqual(after['physical_records'],0);self.assertEqual((after['inodes'],after['dentries'],after['aliases']),(8,17,17))
    def test_directory_subtree_moves_cycles_and_counts(self):
        self.start(initialize=True);root=self.boot();a=self.create('a',root,b'a','directory');b=self.create('b',root,b'b','directory');sub=self.create('sub',a,b'sub','directory');leaf=self.create('leaf',sub,b'leaf')
        old_sub=self.inode(sub);old_leaf=self.inode(leaf);self.good(self.rename('move',root,b'a',b,b'a'))
        self.assertEqual(self.inode(a)['parent'],dict(origin_volume_id=b[0],inode_id=b[1]));self.assertEqual(self.inode(sub),old_sub);self.assertEqual(self.inode(leaf),old_leaf)
        self.assertEqual((self.inode(root)['subdirectories'],self.inode(b)['subdirectories'],self.inode(a)['subdirectories']),(1,1,1))
        old_parent=self.inode(b);self.good(self.rename('same',b,b'a',b,b'renamed'));self.assertEqual(self.inode(b)['generation'],old_parent['generation']+1);self.assertEqual(self.inode(b)['subdirectories'],1)
        self.assertEqual(self.rename('self',b,b'renamed',a,b'bad')['outcome'],65556);self.assertEqual(self.rename('descendant',b,b'renamed',sub,b'bad')['outcome'],65556)
        self.good(self.rename('return',b,b'renamed',root,b'a'));self.assertEqual((self.inode(root)['subdirectories'],self.inode(b)['subdirectories']),(2,0));self.assertEqual(self.inode(sub),old_sub)
        self.stop(crash=True);self.start();self.assertEqual(self.child(root,b'a')['inode']['oid'],dict(origin_volume_id=a[0],inode_id=a[1]));self.stop()
    def test_preconditions_noops_conflicts_roots_and_fences(self):
        self.start(initialize=True);root=self.boot();a=self.create('a',root,b'a','directory');f=self.create('f',root,b'f');g=self.create('g',a,b'g');self.good(self.link('alias',f,a,b'alias'))
        before={oid:self.inode(oid) for oid in (root,a,f,g)}
        for identity,sp,sn,dp,dn in [('same',root,b'f',root,b'f'),('same-inode',root,b'f',a,b'alias')]:
            response=self.rename(identity,sp,sn,dp,dn,expected_child_origin_volume_id=f[0],expected_child_inode_id=f[1],expected_child_generation=before[f]['generation']);self.good(response);self.assertFalse(response['changed']);self.assertTrue(self.rename(identity,sp,sn,dp,dn,expected_child_origin_volume_id=f[0],expected_child_inode_id=f[1],expected_child_generation=before[f]['generation'])['replayed'])
        for oid in before:self.assertEqual(self.inode(oid),before[oid])
        cases=[('different',root,b'f',a,b'g',{},65545),('missing',root,b'absent',a,b'x',{},65553),('identity',root,b'f',a,b'x',dict(expected_child_origin_volume_id=g[0],expected_child_inode_id=g[1]),65554),('child-gen',root,b'f',a,b'x',dict(expected_child_generation=999),65547),('sp-gen',root,b'f',a,b'x',dict(expected_source_parent_generation=999),65542),('dp-gen',root,b'f',a,b'x',dict(expected_destination_parent_generation=999),65542),('contradiction',root,b'f',root,b'f',dict(expected_source_parent_generation=before[root]['generation'],expected_destination_parent_generation=before[root]['generation']+1),65542)]
        for identity,sp,sn,dp,dn,fields,outcome in cases:self.assertEqual(self.rename(identity,sp,sn,dp,dn,**fields)['outcome'],outcome)
        self.assertEqual(self.link('missing',(1,999),a,b'x')['outcome'],6)
        self.assertEqual(self.link('root',root,a,b'x')['outcome'],65550);self.assertEqual(self.link('dir',a,root,b'x')['outcome'],65551);self.assertEqual(self.link('link-missing',(1,999),a,b'x')['outcome'],65546);self.assertEqual(self.link('missing-p',f,(1,999),b'x')['outcome'],65540);self.assertEqual(self.link('notdir',f,f,b'x')['outcome'],65541)
        self.assertEqual(self.link('stale-t',f,a,b'x',expected_target_generation=1)['outcome'],65547);self.assertEqual(self.link('stale-p',f,a,b'x',expected_parent_generation=999)['outcome'],65542)
        v=self.rpc('fs_volume_create',request_id='v',**CREATED);other=(v['volume_id'],11)
        self.assertEqual(self.link('cross',f,other,b'x')['outcome'],65549);self.assertEqual(self.rename('cross-r',root,b'f',other,b'x')['outcome'],65549)
        before_digest=self.rpc('metadata_digest')
        for bad in (b'',b'.',b'..',b'/',b'a\0b',b'x'*256):self.assertNotEqual(self.link('bad',f,a,bad)['status'],0)
        for fields in (dict(replace=True),dict(exchange=True),dict(expected_child_inode_id=f[1]),dict(expected_source_parent_generation=0),dict(path='/f')):
            self.assertNotEqual(self.rename('bad',root,b'f',a,b'x',**fields)['status'],0)
        self.assertEqual(frame(self.sock,**link_request('large',f,a,b'x'))['status'],-95)
        for op in ('unlink','rmdir','fs_unlink','fs_delete_edge','raw_put','exchange','whiteout'):self.assertEqual(self.rpc(op)['status'],-95)
        self.assertEqual(self.rpc('metadata_digest'),before_digest);self.stop()
    def test_cursors_noops_failures_retries_and_unrelated_directory(self):
        self.start(initialize=True);root=self.boot();a=self.create('a',root,b'a','directory');b=self.create('b',root,b'b','directory');c=self.create('c',root,b'c','directory');f=self.create('f',root,b'f')
        for label,parent in [('a',a),('b',b),('c',c)]:
            for n in range(2):self.create(label+str(n),parent,f'e{n}'.encode())
        cursors={oid:self.page(oid,limit=1)['cursor'] for oid in (root,a,b,c)}
        self.good(self.link('link',f,a,b'alias'));self.assertEqual(self.page(a,cursor=cursors[a])['status'],-116)
        for oid in (root,b,c):self.assertEqual(self.page(oid,cursor=cursors[oid])['status'],0)
        cursors[a]=self.page(a,limit=1)['cursor'];self.good(self.rename('same-parent',a,b'e0',a,b'eX'));self.assertEqual(self.page(a,cursor=cursors[a])['status'],-116)
        cursors[a]=self.page(a,limit=1)['cursor'];self.good(self.rename('cross-parent',a,b'eX',b,b'moved'));self.assertEqual(self.page(a,cursor=cursors[a])['status'],-116);self.assertEqual(self.page(b,cursor=cursors[b])['status'],-116)
        for oid in (root,a,b):cursors[oid]=self.page(oid,limit=1)['cursor']
        r=self.rename('move-dir',root,b'a',b,b'a');self.good(r)
        for oid in (root,a,b):self.assertEqual(self.page(oid,cursor=cursors[oid])['status'],-116)
        self.assertEqual(self.page(c,cursor=cursors[c])['status'],0)
        fresh=self.page(b,limit=1)['cursor'];self.assertFalse(self.rename('noop',b,b'a',b,b'a')['changed']);self.assertEqual(self.rename('conflict',b,b'a',b,b'e0')['outcome'],65545)
        self.assertTrue(self.rename('move-dir',root,b'a',b,b'a')['replayed']);self.assertEqual(self.page(b,cursor=fresh)['status'],0);self.stop()
    def test_concurrent_authoritative_page_views(self):
        self.start(initialize=True);root=self.boot();f=self.create('f',root,b'left')
        def mutations():
            for i in range(30):self.good(self.rename(f'r{i}',root,b'left' if i%2==0 else b'right',root,b'right' if i%2==0 else b'left'))
        def reads():
            for _ in range(30):
                r=self.page(root);self.assertEqual(r['status'],0);self.assertEqual(len(r['entries']),1);self.assertIn(bytes.fromhex(r['entries'][0]['name_hex']),(b'left',b'right'));self.assertEqual(r['entries'][0]['child'],dict(origin_volume_id=f[0],inode_id=f[1]))
        with ThreadPoolExecutor(max_workers=2) as pool:
            a=pool.submit(mutations);b=pool.submit(reads);a.result(timeout=20);b.result(timeout=20)
        self.stop()
    def test_crash_and_uncertain_write_boundaries_for_both_operations(self):
        self.start(initialize=True);root=self.boot();a=self.create('a',root,b'a','directory');b=self.create('b',root,b'b','directory');target=self.create('f',root,b'f');self.stop();baseline=inspect(self.data/'hive_kv',73);flag=self.root/'kill'
        current_parent,current_name=root,b'f';phases=('before_proposal','log_before_persist','log_persisted_before_commit','committed_before_apply','before_rocksdb','rocksdb_applied','before_response','response_sent')
        for operation in ('link','rename'):
            for i,phase in enumerate(phases):
                self.start(fault={'HG_TEST_CRASH_PHASE_FILE':str(flag)});flag.write_text(phase)
                destination=a if i%2==0 else b;name=f'n{i}'.encode()
                q=link_request(f'link-{i}',target,destination,b'link-'+name) if operation=='link' else rename_request(f'rename-{i}',current_parent,current_name,destination,name)
                try:self.rpc(**q)
                except (EOFError,OSError):pass
                self.assertEqual(self.process.wait(timeout=12),-9);flag.unlink();self.start();self.good(self.rpc(**q));self.stop()
                if operation=='rename':current_parent,current_name=destination,name
        for operation in ('link','rename'):
            for fail in ('before','after'):
                self.start(fault={'HG_TEST_WRITE_FAILURE':fail});name=(operation+'-'+fail).encode();destination=a if current_parent==b else b
                q=link_request(name.decode(),target,destination,name) if operation=='link' else rename_request(name.decode(),current_parent,current_name,destination,name)
                with self.assertRaises((EOFError,OSError)):self.rpc(**q)
                self.assertEqual(self.process.wait(timeout=12),74);self.start();retry=self.rpc(**q);self.good(retry);self.assertTrue(retry['replayed']);self.stop()
                if operation=='rename':current_parent,current_name=destination,name
        state=inspect(self.data/'hive_kv',73);self.assertEqual(state['counter_digest'],baseline['counter_digest']);self.assertEqual(state['physical_digest'],baseline['physical_digest']);self.assertEqual((state['inodes'],state['dentries'],state['aliases']),(4,13,13))
    def test_actual_old_binary_upgrade_history_replay_and_compaction_refusal(self):
        with patch.object(single,'BINARY',OLD):self.start(initialize=True);root=self.boot();a=self.create('a',root,b'a','directory');f=self.create('f',root,b'f');self.stop()
        olddb=self.root/'before-namespace';shutil.copytree(self.data/'hive_kv',olddb)
        self.start();self.good(self.link('link',f,a,b'alias'));self.good(self.rename('move',root,b'f',a,b'moved'));self.stop()
        old=subprocess.run([OLD,f'--config={self.path}'],capture_output=True,timeout=10);self.assertNotEqual(old.returncode,0);self.assertIn(b'unsupported command',old.stderr)
        shutil.rmtree(self.data/'hive_kv');shutil.copytree(olddb,self.data/'hive_kv');self.start();self.assertEqual(self.child(root,b'f')['status'],-2);self.assertEqual(self.child(a,b'moved')['inode']['ordinary_links'],2)
        self.assertTrue(self.link('link',f,a,b'alias')['replayed']);self.assertTrue(self.rename('move',root,b'f',a,b'moved')['replayed']);self.checkpoint();self.stop()
        old=subprocess.run([OLD,f'--config={self.path}'],capture_output=True,timeout=10);self.assertNotEqual(old.returncode,0);self.assertIn(b'recovery refused',old.stderr)
        self.start();self.assertEqual(self.child(a,b'alias')['inode']['oid'],self.inode(f)['oid']);self.stop()
    def test_actual_old_binary_refuses_rename_only_history(self):
        with patch.object(single,'BINARY',OLD):self.start(initialize=True);root=self.boot();f=self.create('f',root,b'f');self.stop()
        self.start();self.good(self.rename('rename',root,b'f',root,b'm'));self.stop()
        old=subprocess.run([OLD,f'--config={self.path}'],capture_output=True,timeout=10);self.assertNotEqual(old.returncode,0);self.assertIn(b'unsupported command',old.stderr)
        self.start();self.checkpoint();self.stop();old=subprocess.run([OLD,f'--config={self.path}'],capture_output=True,timeout=10);self.assertNotEqual(old.returncode,0)

for method in vars(single.RealRaft):
    if method.startswith('test_'):setattr(SingleNamespace,method,None)

class ClusterNamespace(cluster.Cluster):
    count=4
    def good(self,r):self.assertEqual((r['status'],r.get('outcome')),(0,0),r);return (r['oid']['origin_volume_id'],r['oid']['inode_id'])
    def boot(self,leader):r=self.rpc(leader,'fs_bootstrap',request_id='b',**CREATED);self.assertEqual(r['outcome'],0);self.replicated(r['index']);return (r['volume_id'],11)
    def create(self,node,id,parent,name,kind='file'):
        r=self.rpc(node,'fs_create',request_id=id,parent_origin_volume_id=parent[0],parent_inode_id=parent[1],name_hex=name.hex(),type=kind,**CREATED);return self.good(r)
    def link(self,node,id,target,parent,name,**fields):return self.rpc(node,**link_request(id,target,parent,name,**fields))
    def rename(self,node,id,sp,sn,dp,dn,**fields):return self.rpc(node,**rename_request(id,sp,sn,dp,dn,**fields))
    def inode(self,node,oid):r=self.rpc(node,'fs_object_get',origin_volume_id=oid[0],inode_id=oid[1]);self.assertEqual(r['status'],0);return r['inode']
    def test_concurrent_conflicts_and_serialized_cycle_prevention(self):
        leader=self.start_all();root=self.boot(leader);a=self.create(leader,'a',root,b'a','directory');b=self.create(leader,'b',root,b'b','directory');f=self.create(leader,'f',root,b'f');g=self.create(leader,'g',root,b'g');h=self.create(leader,'h',root,b'h')
        with ThreadPoolExecutor(max_workers=8) as pool:race=list(pool.map(lambda i:self.link(leader,f'same-{i}',f,a,b'same'),range(12)))
        self.assertEqual(sum(not r['outcome'] for r in race),1);self.assertTrue(all(r['outcome'] in (0,65545) for r in race))
        with ThreadPoolExecutor(max_workers=8) as pool:distinct=list(pool.map(lambda i:self.link(leader,f'distinct-{i}',f,b,f'n{i}'.encode()),range(12)))
        for r in distinct:self.good(r)
        self.assertEqual(self.inode(leader,f)['ordinary_links'],14)
        with ThreadPoolExecutor(max_workers=8) as pool:race=list(pool.map(lambda i:self.rename(leader,f'rename-{i}',root,b'f',a,f'r{i}'.encode()),range(12)))
        winners=[i for i,r in enumerate(race) if not r['outcome']];self.assertEqual(len(winners),1);self.assertTrue(all(r['outcome'] in (0,65553) for r in race));current=f'r{winners[0]}'.encode()
        with ThreadPoolExecutor(max_workers=2) as pool:
            one=pool.submit(self.rename,leader,'dest-g',root,b'g',a,b'dest');two=pool.submit(self.rename,leader,'dest-h',root,b'h',a,b'dest');race=[one.result(),two.result()]
        self.assertEqual(sorted(r['outcome'] for r in race),[0,65545])
        with ThreadPoolExecutor(max_workers=2) as pool:
            one=pool.submit(self.rename,leader,'rename-link',a,current,root,b'again');two=pool.submit(self.link,leader,'link-rename',f,root,b'new-link');self.good(one.result());self.good(two.result())
        with ThreadPoolExecutor(max_workers=2) as pool:
            one=pool.submit(self.rename,leader,'rename-attr',root,b'again',a,b'after-attr');two=pool.submit(self.rpc,leader,**attribute('attr-race',f,2,uid=99));self.good(one.result());self.good(two.result())
        self.assertEqual(self.inode(leader,f)['uid'],99)
        with ThreadPoolExecutor(max_workers=2) as pool:
            one=pool.submit(self.rename,leader,'rename-create',a,b'after-attr',root,b'contested')
            two=pool.submit(self.rpc,leader,'fs_create',request_id='create-rename',parent_origin_volume_id=1,parent_inode_id=11,name_hex=b'contested'.hex(),type='file',**CREATED)
            race=[one.result(),two.result()]
        self.assertEqual(sorted(r['outcome'] for r in race),[0,65545])
        generation=self.inode(leader,f)['generation']
        with ThreadPoolExecutor(max_workers=8) as pool:race=list(pool.map(lambda i:self.link(leader,f'expect-{i}',f,b,f'x{i}'.encode(),expected_target_generation=generation),range(12)))
        self.assertEqual(sum(not r['outcome'] for r in race),1);self.assertTrue(all(r['outcome'] in (0,65547) for r in race))
        with ThreadPoolExecutor(max_workers=2) as pool:
            one=pool.submit(self.rename,leader,'cycle-a',root,b'a',b,b'a');two=pool.submit(self.rename,leader,'cycle-b',root,b'b',a,b'b');race=[one.result(),two.result()]
        self.assertEqual(sorted(r['outcome'] for r in race),[0,65556]);self.replicated(max(r['index'] for r in race))
    def test_leader_death_partition_checkpoint_aliases_and_local_data(self):
        leader=self.start_all(faults=True);root=self.boot(leader);a=self.create(leader,'a',root,b'a','directory');f=self.create(leader,'f',root,b'f');flag=self.root/f'crash-{leader}';flag.write_text('committed_before_apply')
        with self.assertRaises((EOFError,OSError)):self.rename(leader,'committed',root,b'f',a,b'moved')
        self.assertEqual(self.processes[leader].wait(timeout=12),-9);flag.unlink();replacement=self.leader(exclude=[leader]);retry=self.rename(replacement,'committed',root,b'f',a,b'moved');self.good(retry);self.assertTrue(retry['replayed']);self.launch(leader);self.replicated(retry['index'])
        follower=next(n for n in self.ports if n!=replacement);self.assertEqual(self.link(follower,'no',f,a,b'no')['status'],-11);self.assertEqual(self.rename(follower,'no-r',a,b'moved',root,b'no')['status'],-11)
        self.network.isolate([replacement])
        with ThreadPoolExecutor(max_workers=2) as pool:
            lost=pool.submit(self.link,replacement,'partition',f,root,b'loser');new=self.leader(exclude=[replacement]);won=self.link(new,'partition',f,root,b'winner');self.good(won);self.assertNotEqual(lost.result(timeout=8)['status'],0)
        self.network.isolate([]);self.replicated(won['index']);self.assertTrue(self.link(new,'partition',f,root,b'winner')['replayed']);self.assertEqual(self.link(new,'partition',f,root,b'loser')['outcome'],6)
        handles={};before={}
        for node in self.ports:
            handles[node]=self.rpc(node,'fragment_allocate')['fragment_id'];data=f'node-{node}'.encode()
            with socket.create_connection(('127.0.0.1',self.ports[node][1])) as peer:peer.sendall(struct.pack('!IIQI',node,0,handles[node],len(data))+data)
            self.wait(lambda:self.fragment_fetch(node,handles[node])==data,'local fragment');self.stop(node)
            before[node]=inspect(self.root/f'n{node}'/'hive_kv',117)
        for node in self.ports:self.launch(node)
        new=self.leader();victim=next(n for n in (1,2,3) if n!=new);self.stop(victim,crash=True);self.stop(4,crash=True)
        for i in range(140):last=self.link(new,f'alias-{i}',f,a,f'e{i:03}'.encode());self.good(last)
        moved=self.rename(new,'dir-move',root,b'a',root,b'renamed');self.good(moved)
        r=self.rpc(new,'raft_checkpoint');self.assertEqual(r['status'],0);self.wait(lambda:self.rpc(new,'raft_status')['snapshot_index']>=r['index'],'durable namespace checkpoint')
        self.launch(victim);self.launch(4);self.replicated(moved['index']);self.wait(lambda:all(self.rpc(n,'raft_status')['snapshot_index']>=moved['index'] for n in (victim,4)),'alias graph checkpoint install')
        for node in self.ports:self.assertEqual(self.fragment_fetch(node,handles[node]),f'node-{node}'.encode());self.stop(node)
        for node in self.ports:
            after=inspect(self.root/f'n{node}'/'hive_kv',117);self.assertEqual(after['counter_digest'],before[node]['counter_digest']);self.assertEqual(after['physical_digest'],before[node]['physical_digest']);self.launch(node)
        new=self.leader();self.replicated(moved['index']);self.assertEqual(self.inode(new,f)['ordinary_links'],142);self.assertTrue(self.rename(new,'dir-move',root,b'a',root,b'renamed')['replayed'])
    def test_follower_and_leader_write_errors(self):
        leader=self.start_all(faults=True);root=self.boot(leader);a=self.create(leader,'a',root,b'a','directory');f=self.create(leader,'f',root,b'f');follower=next(n for n in (1,2,3) if n!=leader)
        marker=self.root/f'failure-{follower}';marker.write_text('after');made=self.link(leader,'follower',f,a,b'alias');self.good(made);self.assertEqual(self.processes[follower].wait(timeout=12),74);marker.unlink();self.launch(follower);self.replicated(made['index'])
        marker=self.root/f'failure-{leader}';marker.write_text('before')
        with self.assertRaises((EOFError,OSError)):self.rename(leader,'leader',root,b'f',a,b'moved')
        self.assertEqual(self.processes[leader].wait(timeout=12),74);marker.unlink();replacement=self.leader(exclude=[leader]);retry=self.rename(replacement,'leader',root,b'f',a,b'moved');self.good(retry);self.assertTrue(retry['replayed']);self.launch(leader);self.replicated(retry['index'])
    def test_actual_old_peer_rejection_and_same_store_upgrade(self):
        self.launch(1,initialize=True);self.launch(2,initialize=True)
        with patch.object(cluster,'BINARY',OLD):self.launch(3,initialize=True)
        self.launch(4,initialize=True);leader=self.leader(exclude=[3]);r=self.rpc(leader,'fs_bootstrap',request_id='boot',**CREATED);self.assertEqual(r['outcome'],0);root=(r['volume_id'],11)
        f=self.create(leader,'f',root,b'f');self.good(self.link(leader,'link',f,root,b'alias'));moved=self.rename(leader,'rename',root,b'f',root,b'moved');self.good(moved);self.replicated(moved['index'],nodes=[1,2,4]);self.wait(lambda:self.rpc(3,'raft_status'),'old diagnostic');self.assertFalse(self.rpc(3,'raft_status')['ready'])
        self.stop(3);self.launch(3);self.replicated(moved['index'])

for method in vars(cluster.Cluster):
    if method.startswith('test_'):setattr(ClusterNamespace,method,None)
if __name__=='__main__':unittest.main(verbosity=2)
