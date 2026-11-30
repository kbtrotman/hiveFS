"""Mixed authoritative namespace history with an independent state oracle."""
import copy,json,os,shutil,socket,struct,subprocess,unittest
from pathlib import Path
from concurrent.futures import ThreadPoolExecutor
import test_cluster_integration as cluster
from stage1_namespace_model import NamespaceModel,canonical,oid,TYPES
INSPECT=os.environ['HG_STAGE1_INSPECT']
class IntegratedNamespace(cluster.Cluster):
    count=4
    def setUp(self):
        super().setUp();self.model=NamespaceModel();self.tick=10;self.physical={};self.retained={};self.commands=[];self.observation=0
        self.addCleanup(self.save_evidence)
    def save_evidence(self):
        if not os.environ.get('HG_ACCEPTANCE_CASE_EVIDENCE'):return
        destination=Path(os.environ['HG_ACCEPTANCE_CASE_EVIDENCE']);destination.mkdir(parents=True,exist_ok=True)
        for log in self.logs:log.flush()
        for file in self.root.glob('node*-log*'):shutil.copyfile(file,destination/file.name)
        (destination/'expected-final.json').write_text(json.dumps(dict(records=self.model.records(),counters=self.model.counters(),position=[self.model.last_term,self.model.last_index]),indent=2)+'\n')
        (destination/'retained-hashes.json').write_text(json.dumps({str(k):v for k,v in self.retained.items()},indent=2)+'\n')
        (destination/'requests-original-results.json').write_text(json.dumps([dict(domain=k[0],request_id=k[1],command=v[0],original_response=v[1]) for k,v in self.model.requests.items()],indent=2)+'\n')
    def time(self,prefix):self.tick+=1;return {prefix+'_seconds':self.tick,prefix+'_nanoseconds':7}
    def qcreate(self,id,p,name,type='file',**attrs):
        q=dict(op='fs_create' if type in ('file','directory') else 'fs_create_special',request_id=id,parent_origin_volume_id=p[0],parent_inode_id=p[1],name_hex=name.hex(),type=type,mode=0o777 if type=='symlink' else 0o755 if type=='directory' else 0o644,uid=0,gid=0,**self.time('created'))
        if type=='symlink':q['target_hex']=b'../dangling/\xff'.hex()
        if type in ('character','block'):q.update(device_major=2**32-1,device_minor=17)
        q.update(attrs);return q
    def qlink(self,id,c,p,name):return dict(op='fs_link',request_id=id,target_origin_volume_id=c[0],target_inode_id=c[1],parent_origin_volume_id=p[0],parent_inode_id=p[1],name_hex=name.hex(),**self.time('changed'))
    def qrename(self,id,sp,sn,dp,dn,replace=False):
        q=dict(op='fs_rename_replace' if replace else 'fs_rename',request_id=id,source_parent_origin_volume_id=sp[0],source_parent_inode_id=sp[1],source_name_hex=sn.hex(),destination_parent_origin_volume_id=dp[0],destination_parent_inode_id=dp[1],destination_name_hex=dn.hex(),**self.time('changed'))
        if replace:q['destination_presence']='any'
        return q
    def qremove(self,id,p,name,dir=False):return dict(op='fs_rmdir' if dir else 'fs_unlink',request_id=id,parent_origin_volume_id=p[0],parent_inode_id=p[1],name_hex=name.hex(),**self.time('changed'))
    def runq(self,q,expected=0):
        leader=self.leader();term=self.rpc(leader,'raft_status')['term'];r=self.rpc(leader,**q);self.model.record(q,r,term,expected);self.commands.append(copy.deepcopy(q));return r
    def create(self,id,p,name,type='file',**attrs):return oid(self.runq(self.qcreate(id,p,name,type,**attrs))['oid'])
    def inspect(self,n,reject=False):
        command=[INSPECT,str(self.root/f'n{n}'/'hive_kv'),'117']+(['--reject-invalid-install'] if reject else [])
        p=subprocess.run(command,capture_output=True,timeout=40);self.assertEqual(p.returncode,0,p.stderr.decode())
        if os.environ.get('HG_ACCEPTANCE_CASE_EVIDENCE'):
            self.observation+=1;destination=Path(os.environ['HG_ACCEPTANCE_CASE_EVIDENCE']);destination.mkdir(parents=True,exist_ok=True);(destination/f'stopped-{self.observation:03d}-node{n}.json').write_bytes(p.stdout)
        return json.loads(p.stdout)
    def stopped(self,reject=False):
        expected=canonical(self.model.records());counters=canonical(self.model.counters())
        for n in self.ports:
            actual=self.inspect(n,reject)
            for row in actual['records']:
                digest=row.pop('encoded_sha256')
                if row['kind']==2 and row['lifecycle']:
                    key=tuple(row['oid'])
                    if key in self.retained:self.assertEqual(digest,self.retained[key])
                    self.retained[key]=digest
            self.assertEqual(canonical(actual['records']),expected);self.assertEqual(canonical(actual['counters']),counters);self.assertEqual(actual['position'],[self.model.last_term,self.model.last_index]);self.assertEqual(actual['settings'],0)
            physical=(actual['physical_records'],actual['physical_digest'])
            if n in self.physical:self.assertEqual(physical,self.physical[n]);self.physical[n]=physical
            else:self.physical[n]=physical
            if reject:self.assertTrue(actual['invalid_install_refused'])
    def stop_all(self):
        self.replicated(self.model.last_index)
        for n in self.ports:self.stop(n)
    def launch_all(self):
        for n in self.ports:self.launch(n,fault=self.faultable(n))
        self.leader();self.replicated(self.model.last_index)
    def check_inode(self,leader,id):
        response=self.rpc(leader,'fs_object_get',origin_volume_id=id[0],inode_id=id[1]);self.assertEqual(response['status'],0);actual=response['inode'];expected=self.model.inodes[id]
        for a,b in [('type','type'),('content','content'),('mode','mode'),('uid','uid'),('gid','gid'),('generation','generation'),('size','size'),('ordinary_links','links'),('subdirectories','subdirs')]:self.assertEqual(actual[a],expected[b],(id,a))
        self.assertEqual(oid(actual['oid']),id);self.assertEqual(actual['parent'],None if expected['parent'] is None else dict(zip(('origin_volume_id','inode_id'),expected['parent'])))
        for t in ('atime','mtime','ctime'):self.assertEqual([actual[t]['seconds'],actual[t]['nanoseconds']],expected[t],(id,t))
        self.assertEqual(response['lifecycle'],'retained-unlinked' if expected['lifecycle'] else 'active')
    def page(self,leader,p,**fields):return self.rpc(leader,'fs_dir_list',parent_origin_volume_id=p[0],parent_inode_id=p[1],**fields)
    def live(self):
        leader=self.leader();anchor=self.rpc(leader,'fs_anchor_get');self.assertEqual(anchor['anchor']['root'],dict(origin_volume_id=1,inode_id=11))
        for id,i in self.model.inodes.items():
            self.check_inode(leader,id)
            if i['type']==2:
                if i['lifecycle']:self.assertEqual(self.page(leader,id)['status'],-116);continue
                entries=[];cursor=''
                while True:
                    p=self.page(leader,id,limit=2,cursor=cursor);self.assertEqual(p['status'],0);entries.extend(p['entries'])
                    if not p['has_more']:break
                    cursor=p['cursor']
                expected=[dict(name_hex=e['name'],child=dict(zip(('origin_volume_id','inode_id'),e['child'])),type=e['type']) for e in self.model.entries(id)]
                self.assertEqual(entries,expected)
        for (p,name),e in self.model.edges.items():
            child=self.rpc(leader,'fs_child_get',parent_origin_volume_id=p[0],parent_inode_id=p[1],name_hex=name);self.assertEqual(child['status'],0);self.assertEqual(oid(child['inode']['oid']),tuple(e['child']));self.assertEqual(child['entry']['generation'],e['generation'])
        for v in self.model.volumes:
            response=self.rpc(leader,'fs_volume_get',volume_id=v);self.assertEqual(response['volume']['root'],dict(origin_volume_id=v,inode_id=11))
        self.replicated(self.model.last_index)
    def test_mixed_history_oracle_replay_failover_quorum_and_compaction(self):
        self.start_all(faults=True)
        # Seed local bytes before capturing the earlier verified private DB prefix.
        handles={}
        for n in self.ports:
            handles[n]=self.rpc(n,'fragment_allocate')['fragment_id'];data=f'physical-node-{n}'.encode()
            with socket.create_connection(('127.0.0.1',self.ports[n][1])) as peer:peer.sendall(struct.pack('!IIQI',n,0,handles[n],len(data))+data)
            self.wait(lambda:self.fragment_fetch(n,handles[n])==data,'initial local bytes')
        denied=dict(op='fs_volume_create',request_id='before-bootstrap',mode=0o755,uid=0,gid=0,**self.time('created'));self.runq(denied,65538)
        bootstrap=dict(op='fs_bootstrap',request_id='bootstrap',mode=0o755,uid=0,gid=0,**self.time('created'));self.runq(bootstrap)
        for v in (2,3):self.runq(dict(op='fs_volume_create',request_id=f'volume-{v}',mode=0o755,uid=0,gid=0,**self.time('created')))
        self.runq(denied,65538);self.stop_all();self.stopped()
        earlier=self.root/'earlier-private-db';shutil.copytree(self.root/'n1/hive_kv',earlier);self.launch_all()
        root=(1,11);a=self.create('a',root,b'a','directory');b=self.create('b',root,b'b','directory');nested=self.create('nested',a,b'nested','directory');leaf=self.create('leaf',nested,b'leaf')
        self.create('foreign-dir',(2,11),b'independent','directory')
        f=self.create('file',a,b'file');self.create('symlink',a,b'link','symlink');self.create('fifo',a,b'pipe','fifo');self.create('char',a,b'character','character');self.create('block',a,b'block','block');victim=self.create('victim',b,b'victim')
        self.runq(dict(op='fs_setattr',request_id='attributes',origin_volume_id=f[0],inode_id=f[1],mask=11,mode=0o6754,uid=42,atime_seconds=-7,atime_nanoseconds=0,**self.time('changed')))
        self.runq(self.qlink('alias-a',f,a,b'alias'));self.runq(self.qlink('alias-b',f,b,b'alias'))
        self.runq(self.qrename('same-parent',a,b'file',a,b'renamed'));self.runq(self.qrename('cross-parent',a,b'renamed',b,b'moved'))
        self.runq(self.qrename('subtree',a,b'nested',b,b'subtree'));self.runq(self.qrename('replace',b,b'moved',b,b'victim',True))
        self.runq(self.qrename('same-inode-noop',a,b'alias',b,b'alias',True))
        for id,p,name in [('one',a,b'alias'),('two',b,b'alias'),('last',b,b'victim')]:self.runq(self.qremove(id,p,name))
        self.runq(self.qremove('not-empty',b,b'subtree',True),65558);self.runq(self.qremove('leaf-unlink',nested,b'leaf'));self.runq(self.qremove('rmdir',b,b'subtree',True))
        self.runq(self.qlink('no-resurrection',f,a,b'no'),65557)
        for n in self.ports:self.assertEqual(self.rpc(n,'raft_status')['snapshot_index'],0,'full history must still exist')
        self.stop_all();self.stopped()
        # Deliberately restore an earlier prefix of this SAME private bound DB.
        # Histories/identities/local bytes are retained; restart never initializes.
        shutil.rmtree(self.root/'n1/hive_kv');shutil.copytree(earlier,self.root/'n1/hive_kv');self.launch_all();self.live()
        c0=self.create('c0',b,b'c0');self.create('c1',b,b'c1');leader=self.leader();cursor=self.page(leader,b,limit=1)['cursor']
        self.runq(dict(op='fs_setattr',request_id='child-attr',origin_volume_id=c0[0],inode_id=c0[1],mask=2,uid=7,**self.time('changed')));self.assertEqual(self.page(leader,b,cursor=cursor)['status'],0)
        self.runq(self.qlink('membership',c0,b,b'c2'));self.assertEqual(self.page(leader,b,cursor=cursor)['status'],-116)
        empty=self.create('empty',a,b'empty','directory');self.runq(self.qremove('remove-empty',a,b'empty',True));fresh=self.create('reuse',a,b'empty','directory');self.assertNotEqual(empty,fresh)
        self.runq(self.qcreate('conflict',a,b'empty'),65545);self.runq(bootstrap);self.runq(self.model.requests['fo','file'][0]);self.assertEqual(self.model.inodes[f]['lifecycle'],1)
        # Concurrent creates and barrier-backed pages must match a serialized prefix.
        leader=self.leader();term=self.rpc(leader,'raft_status')['term'];generation=self.model.inodes[a]['generation'];before=copy.deepcopy(self.model.entries(a));queries=[self.qcreate(f'concurrent-{i}',a,f'race{i}'.encode()) for i in range(6)]
        def reads():return [self.page(leader,a) for _ in range(8)]
        with ThreadPoolExecutor(max_workers=8) as pool:
            reader=pool.submit(reads);futures=[(q,pool.submit(self.rpc,leader,**q)) for q in queries];results=[(q,future.result()) for q,future in futures];pages=reader.result()
        results.sort(key=lambda qr:qr[1]['index'])
        for q,response in results:self.model.record(q,response,term)
        for page in pages:
            k=page['generation']-generation;self.assertTrue(0<=k<=6);names=sorted([e['name'] for e in before]+[q['name_hex'] for q,_ in results[:k]],key=bytes.fromhex)
            self.assertEqual([e['name_hex'] for e in page['entries']],names[:8]);self.assertEqual(page['has_more'],len(names)>8)
        queries=[self.qlink(f'link-race-{i}',c0,b,b'contested') for i in range(6)]
        with ThreadPoolExecutor(max_workers=6) as pool:results=list(zip(queries,pool.map(lambda q:self.rpc(leader,**q),queries)))
        results.sort(key=lambda qr:qr[1]['index']);self.assertEqual(sum(r['outcome']==0 for _,r in results),1)
        for q,response in results:self.model.record(q,response,term,0 if response['outcome']==0 else 65545)
        self.live()
        # Actual commit-before-apply death followed by same-request recovery.
        self.create('crash-victim',b,b'crash-victim','symlink');q=self.qrename('crash-replace',b,b'c1',b,b'crash-victim',True);leader=self.leader();flag=self.root/f'crash-{leader}';flag.write_text('committed_before_apply')
        with self.assertRaises((OSError,EOFError)):self.rpc(leader,**q)
        self.assertEqual(self.processes[leader].wait(timeout=15),-9);flag.unlink();self.leader(exclude=[leader]);r=self.runq(q);self.assertTrue(r['replayed']);self.launch(leader,fault=self.faultable(leader));self.replicated(self.model.last_index)
        # A minority former leader cannot complete a new authoritative operation.
        leader=self.leader();self.network.isolate([leader]);q=self.qcreate('unknown-outcome',(2,11),b'unknown');self.assertNotEqual(self.rpc(leader,**q)['status'],0)
        self.leader(exclude=[leader]);self.runq(q);self.network.isolate([]);self.replicated(self.model.last_index);self.live()
        # Force compacted retained graphs to an existing lagging voter AND learner.
        leader=self.leader();lag=next(n for n in (1,2,3) if n!=leader);self.stop(lag,crash=True);self.stop(4,crash=True)
        for i in range(70):self.create(f'bulk-{i}',a,f'bulk{i}'.encode());self.runq(self.qremove(f'retain-{i}',a,f'bulk{i}'.encode()))
        result=self.rpc(leader,'raft_checkpoint');self.assertEqual(result['status'],0);self.wait(lambda:self.rpc(leader,'raft_status')['snapshot_index']>=result['index'],'durable integrated checkpoint')
        target=result['index'];self.launch(lag,fault=self.faultable(lag));self.launch(4,fault=self.faultable(4));self.replicated(self.model.last_index)
        self.wait(lambda:all(self.rpc(n,'raft_status')['snapshot_index']>=target for n in (lag,4)),'voter and learner native snapshot installation')
        for n in (lag,4):
            text=''.join(p.read_text() for p in self.root.glob(f'node{n}-log*'));self.assertIn('phase=snapshot_installed',text)
        self.runq(self.model.requests['fn','crash-replace'][0]);self.runq(bootstrap);self.live();self.stop_all();self.stopped(reject=True)
        self.launch_all();self.live();self.stop_all();self.stopped()
        print(f'PASS integrated oracle: {len(self.model.inodes)} inodes, {len(self.model.edges)} edges and exact aliases/counters/times/lifecycle across one persistent four-node history; full replay, failover, quorum loss, compaction/install and restart')
for name in vars(cluster.Cluster):
    if name.startswith('test_'):setattr(IntegratedNamespace,name,None)
if __name__=='__main__':unittest.main(verbosity=2)
