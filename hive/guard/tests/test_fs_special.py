"""Real authoritative special metadata and attribute operations; no fixture insertion."""
import json,os,shutil,socket,struct,subprocess,time,unittest
from concurrent.futures import ThreadPoolExecutor
from unittest.mock import patch
import test_raft_integration as single
import test_cluster_integration as cluster
OLD=os.environ['HG_S14A_BINARY'];INSPECT=os.environ['HG_FS_CREATE_INSPECT'];TIME=dict(created_seconds=1,created_nanoseconds=2)
MAX=(1<<64)-1

def frame(path,op,large=True,**fields):
    with socket.socket(socket.AF_UNIX) as peer:
        peer.settimeout(10);peer.connect(str(path));data=json.dumps(dict(op=op,**fields)).encode()
        peer.sendall(struct.pack('!I',len(data)|(0x80000000 if large else 0))+data)
        return json.loads(single.exact(peer,struct.unpack('!I',single.exact(peer,4))[0]))
def creation(id,parent,name,type='symlink',target=b'../missing',**attrs):
    q=dict(op='fs_create_special',request_id=id,parent_origin_volume_id=parent[0],parent_inode_id=parent[1],name_hex=name.hex(),type=type,**TIME)
    if type=='symlink':q['target_hex']=target.hex()
    if type in ('character','block'):q.update(device_major=(1<<32)-1,device_minor=0)
    q.update(attrs);return q

def attribute(id,oid,mask,**fields):return dict(op='fs_setattr',request_id=id,origin_volume_id=oid[0],inode_id=oid[1],mask=mask,changed_seconds=3,changed_nanoseconds=4,**fields)
def inspect(path,clusterid):
    r=subprocess.run([INSPECT,str(path),str(clusterid)],capture_output=True,timeout=20)
    if r.returncode:raise AssertionError(r.stderr.decode())
    return json.loads(r.stdout)

class SingleSpecial(single.RealRaft):
    def boot(self):
        r=self.rpc('fs_bootstrap',request_id='boot',**TIME);self.assertEqual(r['outcome'],0);return (r['volume_id'],11)
    def create(self,id,parent,name,type='symlink',target=b'../missing',**attrs):return frame(self.sock,**creation(id,parent,name,type,target,**attrs))
    def good(self,r):self.assertEqual((r['status'],r.get('outcome')),(0,0),r);return (r['oid']['origin_volume_id'],r['oid']['inode_id'])
    def inode(self,oid):
        r=self.rpc('fs_object_get',origin_volume_id=oid[0],inode_id=oid[1]);self.assertEqual(r['status'],0,r);return r['inode']
    def link(self,oid,large=True):return frame(self.sock,'fs_readlink',large=large,origin_volume_id=oid[0],inode_id=oid[1])
    def attr(self,id,oid,mask,**fields):return self.rpc(**attribute(id,oid,mask,**fields))
    def page(self,parent,**fields):return self.rpc('fs_dir_list',parent_origin_volume_id=parent[0],parent_inode_id=parent[1],**fields)
    def checkpoint(self):
        r=self.rpc('raft_checkpoint');self.assertEqual(r['status'],0);end=time.monotonic()+15
        while time.monotonic()<end:
            if self.rpc('raft_status')['snapshot_index']>=r['index']:return
            time.sleep(.03)
        self.fail('checkpoint not persisted')
    def test_all_types_targets_unattached_and_no_physical_allocation(self):
        self.start(initialize=True);root=self.boot();other=self.rpc('fs_volume_create',request_id='v2',**TIME);self.assertEqual(other['outcome'],0)
        targets=[(b'abs',b'/a/../b'),(b'rel',b'../x'),(b'dangling',b'missing'),(b'self',b'self'),(b'cycle-a',b'cycle-b'),(b'cycle-b',b'cycle-a'),(b'raw',b'\xff/\x80..'),(b'\xff'*255,b'x'*4095)]
        ids=[]
        for name,target in targets:
            r=self.create('r'*128 if len(name)==255 else name.decode(),root,name,target=target,created_seconds=-(1<<63) if len(name)==255 else 2,created_nanoseconds=999999999,uid=(1<<32)-1,gid=(1<<32)-1);oid=self.good(r);ids.append(oid);meta=self.inode(oid)
            self.assertEqual((meta['type'],meta['content'],meta['size'],meta['mode'],meta['target_length'],meta['parent']),(3,2,len(target),0o777,len(target),None))
            read=self.link(oid);self.assertEqual(read['status'],0,read);self.assertEqual(bytes.fromhex(read['target_hex']),target);self.assertNotIn('target_hex',meta)
            child=self.rpc('fs_child_get',parent_origin_volume_id=1,parent_inode_id=11,name_hex=name.hex());self.assertEqual(child['inode']['oid'],meta['oid'])
        for kind,type_ in [('fifo',4),('character',5),('block',6)]:
            oid=self.good(self.create(kind,root,kind.encode(),kind));meta=self.inode(oid);self.assertEqual((meta['type'],meta['content'],meta['size'],meta['ordinary_links'],meta['parent']),(type_,0,0,1,None))
            self.assertEqual(self.link(oid)['status'],-67)
            if type_>=5:self.assertEqual((meta['device_major'],meta['device_minor']),((1<<32)-1,0))
            else:self.assertNotIn('device_major',meta)
        peer=self.good(self.create('unattached',(other['volume_id'],11),b'abs',target=b'/a/../b'));self.assertEqual(peer,(2,12));self.assertNotEqual(peer,ids[0])
        parent=self.inode(root);self.assertEqual((parent['generation'],parent['subdirectories'],parent['ordinary_links']),(12,0,0));self.assertEqual(parent['atime'],dict(seconds=1,nanoseconds=2))
        entries=[];cursor=''
        while True:
            page=self.page(root,cursor=cursor);self.assertEqual(page['status'],0);entries+=page['entries']
            if not page['has_more']:break
            cursor=page['cursor']
        self.assertEqual({e['type'] for e in entries},{3,4,5,6});self.assertEqual([bytes.fromhex(e['name_hex']) for e in entries],sorted([name for name,_ in targets]+[b'fifo',b'character',b'block']))
        self.stop();self.assertEqual(inspect(self.data/'hive_kv',73),dict(inodes=14,dentries=12,aliases=12,physical_records=0));self.start();self.assertEqual(self.link(ids[-1])['target_length'],4095);self.stop()
    def test_attributes_masks_noops_privilege_policy_and_cursors(self):
        self.start(initialize=True);root=self.boot();fifo=self.good(self.create('fifo',root,b'a','fifo'));sym=self.good(self.create('sym',root,b'b'));dev=self.good(self.create('dev',root,b'c','character'))
        cursor=self.page(root,limit=1)['cursor'];oldroot=self.inode(root)
        for num,(mask,fields) in enumerate([(1,dict(mode=0o6755)),(2,dict(uid=7)),(4,dict(gid=8)),(8,dict(atime_seconds=-(1<<63),atime_nanoseconds=999999999)),(16,dict(mtime_seconds=(1<<63)-1,mtime_nanoseconds=0))]):
            before=self.inode(fifo);r=self.attr(f'a-{num}',fifo,mask,expected_generation=before['generation'],**fields);self.good(r);self.assertTrue(r['changed']);self.assertEqual(r['generation'],before['generation']+1)
        before=self.inode(fifo);self.assertEqual(before['mode'],0o755);self.assertEqual(self.inode(root),oldroot);self.assertEqual(self.page(root,cursor=cursor)['status'],0)
        noop=self.attr('noop',fifo,1,mode=before['mode'],expected_generation=before['generation']);self.good(noop);self.assertFalse(noop['changed']);self.assertEqual(self.inode(fifo),before)
        zero=self.attr('zero',fifo,31,mode=0,uid=0,gid=0,atime_seconds=0,atime_nanoseconds=0,mtime_seconds=0,mtime_nanoseconds=0);self.good(zero)
        now=self.inode(fifo);self.assertEqual((now['mode'],now['uid'],now['gid'],now['atime'],now['mtime']),(0,0,0,dict(seconds=0,nanoseconds=0),dict(seconds=0,nanoseconds=0)))
        self.assertEqual(now['ctime'],dict(seconds=3,nanoseconds=4));self.assertTrue(self.attr('zero',fifo,31,mode=0,uid=0,gid=0,atime_seconds=0,atime_nanoseconds=0,mtime_seconds=0,mtime_nanoseconds=0)['replayed'])
        self.assertEqual(self.attr('zero',fifo,1,mode=0)['outcome'],6)
        self.assertEqual(self.attr('stale',fifo,2,uid=9,expected_generation=1)['outcome'],65547);self.assertEqual(self.inode(fifo),now)
        self.assertEqual(self.attr('symlink-mode',sym,1,mode=0)['outcome'],65548);self.assertEqual(self.link(sym)['target_hex'],b'../missing'.hex())
        self.good(self.attr('link-owner',sym,6,uid=(1<<32)-1,gid=0));self.assertEqual(self.inode(sym)['mode'],0o777)
        olddev=self.inode(dev);self.good(self.attr('dev-time',dev,16,mtime_seconds=0,mtime_nanoseconds=0));newdev=self.inode(dev)
        for key in ('oid','type','content','size','ordinary_links','device_major','device_minor','parent','atime'):self.assertEqual(newdev[key],olddev[key])
        changed=self.attr('root',root,1,mode=0o700,expected_generation=oldroot['generation']);self.good(changed)
        self.assertEqual(self.page(root,cursor=cursor)['status'],-116);self.assertEqual(self.inode(root)['parent'],dict(origin_volume_id=1,inode_id=11));self.assertEqual(self.inode(root)['ordinary_links'],0)
        self.stop(crash=True);self.start();self.assertTrue(self.attr('root',root,1,mode=0o700,expected_generation=oldroot['generation'])['replayed']);self.assertEqual(self.inode(fifo),now);self.stop()
    def test_strict_payloads_frame_bounds_and_legacy_fences(self):
        self.start(initialize=True);root=self.boot();maxlink=self.good(self.create('max',root,b'max',target=b'\xff'*4095));self.assertEqual(self.link(maxlink,large=False)['status'],-7)
        self.assertEqual(self.link((1,999))['status'],-2);self.assertEqual(self.link((0,11))['status'],-22);self.assertEqual(self.link(root)['status'],-67)
        before=self.rpc('metadata_digest')
        for target in (b'',b'\0',b'a\0b',b'x'*4096):self.assertNotEqual(self.create('bad',root,b'bad',target=target)['status'],0)
        for kind,fields in [('fifo',dict(target_hex='61')),('fifo',dict(device_major=0,device_minor=0)),('character',dict(device_major=-1)),('block',dict(device_minor=1<<32)),('socket',{}),('symlink',dict(mode=0o755))]:
            self.assertNotEqual(self.create('bad',root,b'bad',kind,**fields)['status'],0)
        for changes in (dict(mask=0),dict(mask=32),dict(mask=2),dict(mask=1,uid=0),dict(mask=8,atime_seconds=0),dict(mask=1,ctime_seconds=0),dict(mask=1,mode=0o100644),dict(mask=1,size=1),dict(mask=1,target_hex='61'),dict(mask=1,device_major=1),dict(mask=1,expected_generation=0),dict(mask=1,changed_nanoseconds=1000000000)):
            q=attribute('invalid',root,1,mode=0);q.update(changes);self.assertNotEqual(self.rpc(**q)['status'],0,changes)
        self.assertEqual(frame(self.sock,'setting_put',request_id='bypass',key='x',value='x')['status'],-95)
        for op in ('rename','hard_link','unlink','rmdir','write','truncate','junction','raw_put','allocation_fixture'):
            self.assertEqual(self.rpc(op)['status'],-95)
        q=creation('too-large',root,b'big',target=b'x'*4095)
        with self.assertRaises((EOFError,OSError)):frame(self.sock,**q,large=False)
        with socket.socket(socket.AF_UNIX) as peer:
            peer.settimeout(3);peer.connect(str(self.sock));peer.sendall(struct.pack('!I',0x80000000|12289));self.assertEqual(peer.recv(1),b'')
        self.assertEqual(self.rpc('metadata_digest'),before);self.stop()
    def test_creation_and_attribute_crashes_and_uncertain_writes(self):
        self.start(initialize=True);root=self.boot();target=self.good(self.create('target',root,b'target','fifo'));self.stop();flag=self.root/'kill'
        phases=('before_proposal','log_before_persist','log_persisted_before_commit','committed_before_apply','before_rocksdb','rocksdb_applied','before_response','response_sent')
        for operation in ('create','attrs'):
            for i,phase in enumerate(phases):
                self.start(fault={'HG_TEST_CRASH_PHASE_FILE':str(flag)});flag.write_text(phase)
                request=creation(f'{operation}-{i}',root,f'c{i}'.encode(),target=b'\xff'*4095) if operation=='create' else attribute(f'{operation}-{i}',target,2,uid=i+1)
                try:frame(self.sock,**request,large=operation=='create')
                except (EOFError,OSError):pass
                self.assertEqual(self.process.wait(timeout=12),-9);flag.unlink();self.start();self.good(frame(self.sock,**request,large=operation=='create'));self.stop()
        for operation in ('create','attrs'):
            for failure in ('before','after'):
                self.start(fault={'HG_TEST_WRITE_FAILURE':failure})
                request=creation(f'{operation}-{failure}',root,failure.encode(),'character') if operation=='create' else attribute(f'{operation}-{failure}',target,4,gid=1 if failure=='before' else 2)
                with self.assertRaises((EOFError,OSError)):frame(self.sock,**request,large=operation=='create')
                self.assertEqual(self.process.wait(timeout=12),74);self.start();retry=frame(self.sock,**request,large=operation=='create');self.good(retry);self.assertTrue(retry['replayed']);self.stop()
        state=inspect(self.data/'hive_kv',73);self.assertEqual((state['inodes'],state['dentries'],state['aliases'],state['physical_records']),(12,11,11,0))
    def test_old_binary_retained_compacted_upgrade_and_full_replay(self):
        with patch.object(single,'BINARY',OLD):self.start(initialize=True);root=self.boot();self.stop()
        olddb=self.root/'before-new';shutil.copytree(self.data/'hive_kv',olddb)
        self.start();made=self.create('link',root,b'l',target=b'../\xff');oid=self.good(made);changed=self.attr('attr',oid,2,uid=999);self.good(changed);self.stop()
        old=subprocess.run([OLD,f'--config={self.path}'],capture_output=True,timeout=10);self.assertNotEqual(old.returncode,0);self.assertIn(b'graph validation refused',old.stderr)
        shutil.rmtree(self.data/'hive_kv');shutil.copytree(olddb,self.data/'hive_kv')
        old=subprocess.run([OLD,f'--config={self.path}'],capture_output=True,timeout=10);self.assertNotEqual(old.returncode,0);self.assertIn(b'unsupported command',old.stderr)
        self.start();self.assertEqual(self.link(oid)['target_hex'],b'../\xff'.hex());self.assertEqual(self.inode(oid)['uid'],999)
        self.assertTrue(self.create('link',root,b'l',target=b'../\xff')['replayed']);self.assertTrue(self.attr('attr',oid,2,uid=999)['replayed']);self.checkpoint();self.stop()
        shutil.rmtree(self.data/'hive_kv');shutil.copytree(olddb,self.data/'hive_kv')
        old=subprocess.run([OLD,f'--config={self.path}'],capture_output=True,timeout=10);self.assertNotEqual(old.returncode,0);self.assertIn(b'recovery refused',old.stderr)
        self.start();self.assertEqual(self.inode(oid)['uid'],999);self.stop()
    def test_readlink_storage_corruption_fail_stop_and_recovery(self):
        self.start(initialize=True);root=self.boot();oid=self.good(self.create('link',root,b'link',target=b'x'*4095));before=self.rpc('metadata_digest');self.stop()
        for failure in ('io','corrupt'):
            self.start(fault={'HG_TEST_FS_READ_FAILURE':failure})
            with self.assertRaises((OSError,EOFError)):self.link(oid)
            self.assertEqual(self.process.wait(timeout=10),74);self.start();self.assertEqual(self.rpc('metadata_digest'),before);self.assertEqual(self.link(oid)['target_length'],4095);self.stop()
    def test_old_binary_refuses_attribute_only_history(self):
        with patch.object(single,'BINARY',OLD):self.start(initialize=True);root=self.boot();self.stop()
        self.start();self.good(self.attr('attr-root',root,1,mode=0o700));self.stop()
        old=subprocess.run([OLD,f'--config={self.path}'],capture_output=True,timeout=10);self.assertNotEqual(old.returncode,0);self.assertIn(b'unsupported command',old.stderr)
        self.start();self.checkpoint();self.stop();old=subprocess.run([OLD,f'--config={self.path}'],capture_output=True,timeout=10);self.assertNotEqual(old.returncode,0)

for name in vars(single.RealRaft):
    if name.startswith('test_'):setattr(SingleSpecial,name,None)

class ClusterSpecial(cluster.Cluster):
    count=4
    def create(self,node,id,parent,name,type='symlink',target=b'../missing',**attrs):return self.rpc(node,**creation(id,parent,name,type,target,**attrs))
    def good(self,r):self.assertEqual((r['status'],r.get('outcome')),(0,0),r);return (r['oid']['origin_volume_id'],r['oid']['inode_id'])
    def boot(self,leader):r=self.rpc(leader,'fs_bootstrap',request_id='b',**TIME);self.assertEqual(r['outcome'],0);self.replicated(r['index']);return (r['volume_id'],11)
    def test_concurrency_expected_generations_partition_and_reads(self):
        leader=self.start_all();root=self.boot(leader);target=self.good(self.create(leader,'target',root,b'target','fifo'));follower=next(n for n in self.ports if n!=leader)
        self.assertEqual(self.create(follower,'no',root,b'no')['status'],-11);self.assertEqual(self.rpc(follower,**attribute('no',target,2,uid=1))['status'],-11)
        self.assertEqual(self.rpc(follower,'fs_readlink',origin_volume_id=1,inode_id=target[1])['status'],-11)
        with ThreadPoolExecutor(max_workers=8) as pool:race=list(pool.map(lambda i:self.create(leader,f'name-{i}',root,b'same',['symlink','fifo','block'][i%3]),range(12)))
        self.assertEqual(sum(not r['outcome'] for r in race),1);self.assertTrue(all(r['outcome'] in (0,65545) for r in race))
        with ThreadPoolExecutor(max_workers=8) as pool:race=list(pool.map(lambda i:self.rpc(leader,**attribute(f'attr-{i}',target,2,uid=i+1,expected_generation=1)),range(12)))
        winners=[r for r in race if not r['outcome']];self.assertEqual(len(winners),1);self.assertTrue(all(r['outcome'] in (0,65547) for r in race));self.replicated(max(r['index'] for r in race))
        self.network.isolate([leader])
        with ThreadPoolExecutor(max_workers=2) as pool:
            lost=pool.submit(self.rpc,leader,**attribute('partition',target,4,gid=99));new=self.leader(exclude=[leader]);winner=self.rpc(new,**attribute('partition',target,4,gid=9));self.good(winner);self.assertNotEqual(lost.result(timeout=8)['status'],0)
        self.network.isolate([]);self.replicated(winner['index']);self.assertTrue(self.rpc(new,**attribute('partition',target,4,gid=9))['replayed']);self.assertEqual(self.rpc(new,**attribute('partition',target,4,gid=99))['outcome'],6)
    def test_committed_attribute_failover_checkpoint_new_graph_and_local_data(self):
        leader=self.start_all(faults=True);root=self.boot(leader);target=self.good(self.create(leader,'target',root,b'target','fifo'));flag=self.root/f'crash-{leader}';flag.write_text('committed_before_apply')
        with self.assertRaises((EOFError,OSError)):self.rpc(leader,**attribute('committed',target,2,uid=9))
        self.assertEqual(self.processes[leader].wait(timeout=12),-9);flag.unlink();replacement=self.leader(exclude=[leader]);retry=self.rpc(replacement,**attribute('committed',target,2,uid=9));self.good(retry);self.assertTrue(retry['replayed']);self.launch(leader);self.replicated(retry['index'])
        handles={}
        for node in self.ports:
            handles[node]=self.rpc(node,'fragment_allocate')['fragment_id'];data=f'local-{node}'.encode()
            with socket.create_connection(('127.0.0.1',self.ports[node][1])) as peer:peer.sendall(struct.pack('!IIQI',node,0,handles[node],len(data))+data)
            self.wait(lambda:self.fragment_fetch(node,handles[node])==data,'local fragment')
        victim=next(n for n in (1,2,3) if n!=replacement);self.stop(victim,crash=True);self.stop(4,crash=True)
        for i in range(140):
            kind=['symlink','fifo','character','block'][i%4];last=self.create(replacement,f'n{i}',root,f'n{i:03}'.encode(),kind,target=b'x'*128);self.good(last)
        maxlink=self.good(frame(self.configs[replacement]['guard_socket'],**creation('max-link',root,b'max-link',target=b'\xff'*4095)))
        changed=self.rpc(replacement,**attribute('last',maxlink,6,uid=7,gid=8));self.good(changed)
        r=self.rpc(replacement,'raft_checkpoint');self.assertEqual(r['status'],0);self.wait(lambda:self.rpc(replacement,'raft_status')['snapshot_index']>=r['index'],'durable checkpoint')
        self.launch(victim);self.launch(4);self.replicated(changed['index']);self.wait(lambda:all(self.rpc(n,'raft_status')['snapshot_index']>=changed['index'] for n in (victim,4)),'special graph install')
        for node in self.ports:
            self.assertEqual(self.fragment_fetch(node,handles[node]),f'local-{node}'.encode());self.assertEqual(self.rpc(node,'fragment_allocate')['fragment_id'],handles[node]+1);self.stop(node)
        for node in self.ports:self.launch(node)
        leader=self.leader();self.replicated(changed['index']);self.assertTrue(self.rpc(leader,**attribute('last',maxlink,6,uid=7,gid=8))['replayed'])
        self.assertEqual(frame(self.configs[leader]['guard_socket'],'fs_readlink',origin_volume_id=1,inode_id=maxlink[1])['target_hex'],(b'\xff'*4095).hex())
        for node in self.ports:self.stop(node)
        for node in self.ports:self.assertEqual(inspect(self.root/f'n{node}'/'hive_kv',117)['dentries'],142)
    def test_follower_and_leader_persistence_errors(self):
        leader=self.start_all(faults=True);root=self.boot(leader);target=self.good(self.create(leader,'target',root,b'target','fifo'));follower=next(n for n in (1,2,3) if n!=leader)
        marker=self.root/f'failure-{follower}';marker.write_text('after');made=self.create(leader,'follower-fault',root,b'link');self.good(made)
        self.assertEqual(self.processes[follower].wait(timeout=12),74);marker.unlink();self.launch(follower);self.replicated(made['index'])
        marker=self.root/f'failure-{leader}';marker.write_text('before')
        with self.assertRaises((EOFError,OSError)):self.rpc(leader,**attribute('leader-fault',target,2,uid=55))
        self.assertEqual(self.processes[leader].wait(timeout=12),74);marker.unlink();replacement=self.leader(exclude=[leader]);retry=self.rpc(replacement,**attribute('leader-fault',target,2,uid=55));self.good(retry);self.assertTrue(retry['replayed']);self.launch(leader);self.replicated(retry['index'])
    def test_actual_old_peer_isolation_and_upgrade(self):
        self.launch(1,initialize=True);self.launch(2,initialize=True)
        with patch.object(cluster,'BINARY',OLD):self.launch(3,initialize=True)
        self.launch(4,initialize=True);leader=self.leader(exclude=[3]);r=self.rpc(leader,'fs_bootstrap',request_id='boot',**TIME);self.assertEqual(r['outcome'],0);root=(r['volume_id'],11)
        created=self.create(leader,'new',root,b'link');oid=self.good(created);changed=self.rpc(leader,**attribute('new',oid,2,uid=7));self.good(changed);self.replicated(changed['index'],nodes=[1,2,4]);self.wait(lambda:self.rpc(3,'raft_status'),'old diagnostic');self.assertFalse(self.rpc(3,'raft_status')['ready'])
        self.stop(3);self.launch(3);self.replicated(changed['index'])

for name in vars(cluster.Cluster):
    if name.startswith('test_'):setattr(ClusterSpecial,name,None)
if __name__=='__main__':unittest.main(verbosity=2)
