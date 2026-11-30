"""Real S1-7A operations, not offline namespace creation fixtures."""
import os,subprocess,shutil,struct,socket,time,unittest,json
from concurrent.futures import ThreadPoolExecutor
from unittest.mock import patch
import test_fs_namespace as ns
import test_raft_integration as single
import test_cluster_integration as cluster
TIME=ns.TIME;CREATED=ns.CREATED;OLD=os.environ['HG_S16A_BINARY']
def remove_request(id,p,n,dir=False,**fields):return dict(op='fs_rmdir' if dir else 'fs_unlink',request_id=id,parent_origin_volume_id=p[0],parent_inode_id=p[1],name_hex=n.hex(),**TIME,**fields)
def replace_request(id,sp,sn,dp,dn,**fields):
    q=ns.rename_request(id,sp,sn,dp,dn);q.update(op='fs_rename_replace',destination_presence='any');q.update(fields);return q
class SingleLifecycle(ns.SingleNamespace):
    def remove(self,id,p,n,dir=False,**fields):return self.rpc(**remove_request(id,p,n,dir,**fields))
    def replace(self,id,sp,sn,dp,dn,**fields):return self.rpc(**replace_request(id,sp,sn,dp,dn,**fields))
    def state(self,oid):
        r=self.rpc('fs_object_get',origin_volume_id=oid[0],inode_id=oid[1]);self.assertEqual(r['status'],0,r);return r
    def test_all_types_multi_final_alias_name_reuse_and_diagnostic_reads(self):
        self.start(initialize=True);root=self.boot();other=self.rpc('fs_volume_create',request_id='volume',**CREATED);roots=[root,(other['volume_id'],11)]
        for index,parent in enumerate(roots):
            for kind in ('file','symlink','fifo','character','block'):
                key=f'{index}-{kind}';f=self.create(key,parent,key.encode(),kind);before=self.inode(f);self.good(self.link(key+'-link',f,parent,(key+'-alias').encode()))
                r=self.remove(key+'-remove',parent,key.encode(),expected_child_origin_volume_id=f[0],expected_child_inode_id=f[1]);self.good(r);self.assertTrue(r['removed']);self.assertEqual(r['lifecycle'],'active');self.assertEqual(self.inode(f)['ordinary_links'],1)
                r=self.remove(key+'-last',parent,(key+'-alias').encode());self.good(r);self.assertEqual(r['lifecycle'],'retained-unlinked');self.assertTrue(self.remove(key+'-last',parent,(key+'-alias').encode())['replayed'])
                after=self.inode(f);self.assertEqual(self.state(f)['lifecycle'],'retained-unlinked');self.assertEqual(after['ordinary_links'],0);self.assertEqual(after['generation'],before['generation']+3)
                for field in ('oid','type','content','mode','uid','gid','size','atime','mtime','device_major','device_minor','target_length'):
                    if field in before:self.assertEqual(after[field],before[field])
                if kind=='symlink':
                    r=ns.frame(self.sock,'fs_readlink',origin_volume_id=f[0],inode_id=f[1]);self.assertEqual(r['target_hex'],'ff'*4095);self.assertEqual(r['lifecycle'],'retained-unlinked')
                self.assertEqual(self.child(parent,key.encode())['status'],-2);self.assertEqual(self.link(key+'-no',f,parent,b'resurrect')['outcome'],65557)
                self.assertEqual(self.rpc(**ns.attribute(key+'-attr',f,2,uid=42))['outcome'],65557)
                fresh=self.create(key+'-reuse',parent,key.encode());self.assertNotEqual(f,fresh)
        self.checkpoint();self.stop(crash=True);self.start();self.assertEqual(self.state(f)['lifecycle'],'retained-unlinked');self.stop()
    def test_rmdir_detachment_nonempty_and_retained_mutation_fences(self):
        self.start(initialize=True);root=self.boot();d=self.create('d',root,b'd','directory');root_before=self.inode(root)
        for kind in ('file','directory','symlink','fifo','character','block'):
            f=self.create('in-'+kind,d,kind.encode(),kind);self.assertEqual(self.remove('nonempty-'+kind,root,b'd',True)['outcome'],65558)
            self.good(self.remove('clear-'+kind,d,kind.encode(),kind=='directory'))
        r=self.remove('rmdir',root,b'd',True);self.good(r);self.assertEqual(r['lifecycle'],'retained-unlinked');self.assertEqual(self.inode(root)['subdirectories'],root_before['subdirectories']-1)
        inode=self.inode(d);self.assertIsNone(inode['parent']);self.assertEqual(inode['ordinary_links'],0);self.assertEqual(inode['subdirectories'],0)
        self.assertEqual(self.page(d)['status'],-116);self.assertEqual(self.child(d,b'none')['status'],-116)
        self.assertEqual(self.rpc('fs_create',request_id='bad-parent',parent_origin_volume_id=d[0],parent_inode_id=d[1],name_hex='61',type='file',**CREATED)['outcome'],65557)
        f=self.create('f',root,b'f');self.assertEqual(self.link('bad-link',f,d,b'x')['outcome'],65557)
        self.assertEqual(self.rename('bad-source',d,b'x',root,b'x')['outcome'],65557);self.assertEqual(self.replace('bad-dest',root,b'f',d,b'x')['outcome'],65557)
        for op in ('fs_resurrect','fs_reclaim','fs_lifecycle_set','fs_delete_inode','fragment_delete','unlink','rmdir'):self.assertEqual(self.rpc(op)['status'],-95)
        self.stop()
    def test_replacement_all_type_pairs_preserves_victim_and_source_payload(self):
        self.start(initialize=True);root=self.boot();p=self.create('p',root,b'p','directory');kinds=('file','symlink','fifo','character','block')
        for a in kinds:
            for b in kinds:
                key=a+'-'+b;s=self.create(key+'s',root,(key+'s').encode(),a);v=self.create(key+'v',p,(key+'v').encode(),b);old=self.inode(s);victim=self.inode(v)
                if a==b:self.good(self.link(key+'extra',v,root,(key+'extra').encode()))
                r=self.replace(key,root,(key+'s').encode(),p,(key+'v').encode(),destination_presence='present',expected_destination_origin_volume_id=v[0],expected_destination_inode_id=v[1],expected_destination_generation=self.inode(v)['generation']);self.good(r)
                self.assertEqual(r['replaced_oid'],dict(origin_volume_id=v[0],inode_id=v[1]));self.assertEqual(r['replaced_lifecycle'],'active' if a==b else 'retained-unlinked')
                self.assertEqual(self.child(p,(key+'v').encode())['inode']['oid'],old['oid']);self.assertEqual(self.child(root,(key+'s').encode())['status'],-2)
                for field in ('oid','type','content','size','mode','uid','gid','atime','mtime','device_major','device_minor','target_length'):
                    if field in old:self.assertEqual(self.inode(s)[field],old[field])
                    if field in victim:self.assertEqual(self.inode(v)[field],victim[field])
        self.stop()
    def test_directory_net_counts_canonical_parents_cycles_and_noops(self):
        self.start(initialize=True);root=self.boot();a=self.create('a',root,b'a','directory');b=self.create('b',root,b'b','directory');s=self.create('s',a,b's','directory');v=self.create('v',a,b'v','directory');sub=self.create('sub',s,b'sub','directory');before_sub=self.inode(sub);before_a=self.inode(a)
        r=self.replace('same-parent',a,b's',a,b'v');self.good(r);self.assertEqual(self.inode(a)['subdirectories'],before_a['subdirectories']-1);self.assertEqual(self.inode(a)['generation'],before_a['generation']+1);self.assertIsNone(self.inode(v)['parent']);self.assertEqual(self.inode(sub),before_sub)
        victim=self.create('victim',b,b'victim','directory');sa=self.inode(a);db=self.inode(b);moved=self.inode(s)
        r=self.replace('cross',a,b'v',b,b'victim');self.good(r);self.assertEqual(self.inode(a)['subdirectories'],sa['subdirectories']-1);self.assertEqual(self.inode(b)['subdirectories'],db['subdirectories']);self.assertEqual(self.inode(a)['generation'],sa['generation']+1);self.assertEqual(self.inode(b)['generation'],db['generation']+1);self.assertEqual(self.inode(s)['parent'],db['oid']);self.assertEqual(self.inode(s)['subdirectories'],moved['subdirectories'])
        before=self.inode(s);self.assertFalse(self.replace('same',b,b'victim',b,b'victim')['changed']);self.assertEqual(self.inode(s),before)
        self.assertEqual(self.replace('cycle',root,b'b',sub,b'cycle')['outcome'],65556)
        nonempty=self.create('nonempty',a,b'ne','directory');self.create('inside',nonempty,b'inside');self.assertEqual(self.replace('nonempty-conflict',b,b'victim',a,b'ne')['outcome'],65558)
        f=self.create('f',root,b'f');self.assertEqual(self.replace('mismatch',root,b'f',a,b'ne')['outcome'],65559);self.assertEqual(self.replace('mismatch2',a,b'ne',root,b'f')['outcome'],65559)
        self.good(self.link('f-alias',f,a,b'f'));states=[self.inode(x) for x in (root,a,f)];self.assertFalse(self.replace('aliases',root,b'f',a,b'f')['changed']);self.assertEqual(states,[self.inode(x) for x in (root,a,f)]);self.stop()
    def test_preconditions_nonoverwrite_cursor_and_reference_guards(self):
        self.start(initialize=True);root=self.boot();p=self.create('p',root,b'p','directory');u=self.create('u',root,b'u','directory');f=self.create('f',root,b'f');v=self.create('v',p,b'v');self.create('p-extra',p,b'extra');self.create('u0',u,b'0');self.create('u1',u,b'1')
        root_cursor=self.page(root,limit=1)['cursor'];p_cursor=self.page(p,limit=1)['cursor'];u_cursor=self.page(u,limit=1)['cursor']
        self.assertEqual(self.rename('old',root,b'f',p,b'v')['outcome'],65545)
        cases=[dict(destination_presence='absent'),dict(destination_presence='present',expected_destination_inode_id=999,expected_destination_origin_volume_id=1),dict(destination_presence='present',expected_destination_generation=999),dict(expected_child_origin_volume_id=1,expected_child_inode_id=999),dict(expected_source_parent_generation=999),dict(expected_destination_parent_generation=999),dict(expected_child_generation=999)]
        for i,fields in enumerate(cases):self.assertNotEqual(self.replace('bad-'+str(i),root,b'f',p,b'v',**fields)['outcome'],0)
        self.assertEqual(self.page(root,cursor=root_cursor)['status'],0);self.assertEqual(self.page(p,cursor=p_cursor)['status'],0)
        r=self.replace('yes',root,b'f',p,b'v');self.good(r);self.assertTrue(self.replace('yes',root,b'f',p,b'v')['replayed']);self.assertEqual(self.replace('yes',root,b'f',p,b'x')['outcome'],6)
        self.assertEqual(self.page(root,cursor=root_cursor)['status'],-116);self.assertEqual(self.page(p,cursor=p_cursor)['status'],-116);self.assertEqual(self.page(u,cursor=u_cursor)['status'],0)
        self.assertEqual(self.replace('expected-present-missing',p,b'v',root,b'new',destination_presence='present')['outcome'],65560)
        self.good(self.replace('expected-absence',p,b'v',root,b'new',destination_presence='absent'));self.good(self.rename('restore',root,b'new',p,b'v'))
        current=self.inode(f);self.assertEqual(self.remove('stale',p,b'v',expected_child_generation=current['generation']-1)['outcome'],65547);self.good(self.remove('last',p,b'v'))
        fresh=self.create('reuse',p,b'v');self.assertEqual(self.remove('stale-name',p,b'v',expected_child_origin_volume_id=f[0],expected_child_inode_id=f[1])['outcome'],65554);self.assertNotEqual(f,fresh)
        self.assertEqual(self.remove('wrong',root,b'p')['outcome'],65559);self.assertEqual(self.remove('missing',root,b'absent')['outcome'],65553)
        for fields in (dict(expected_child_inode_id=1),dict(expected_parent_generation=0),dict(path='/f')):self.assertNotEqual(self.remove('invalid',p,b'v',**fields)['status'],0)
        for fields in (dict(destination_presence='what'),dict(destination_presence='absent',expected_destination_generation=1),dict(expected_destination_inode_id=1)):self.assertNotEqual(self.replace('invalid',p,b'v',root,b'z',**fields)['status'],0)
        self.stop()
    def test_crashes_storage_errors_all_three_commands_and_replay(self):
        self.start(initialize=True);root=self.boot();self.stop();flag=self.root/'crash'
        phases=('before_proposal','log_before_persist','log_persisted_before_commit','committed_before_apply','before_rocksdb','rocksdb_applied','before_response','response_sent')
        for operation in ('unlink','rmdir','replace'):
            for i,phase in enumerate(phases+('failure-before','failure-after')):
                self.start();key=operation+str(i);f=self.create(key,root,key.encode(),'directory' if operation=='rmdir' else 'symlink')
                if operation=='replace':self.create(key+'v',root,(key+'v').encode(),'fifo')
                self.stop();before=ns.inspect(self.data/'hive_kv',73);self.start(fault={'HG_TEST_WRITE_FAILURE':phase.split('-')[1]} if phase.startswith('failure-') else {'HG_TEST_CRASH_PHASE_FILE':str(flag)})
                if not phase.startswith('failure-'):flag.write_text(phase)
                q=replace_request(key,root,key.encode(),root,(key+'v').encode()) if operation=='replace' else remove_request(key,root,key.encode(),operation=='rmdir')
                try:self.rpc(**q)
                except (EOFError,OSError):pass
                self.assertEqual(self.process.wait(timeout=12),74 if phase.startswith('failure-') else -9)
                if flag.exists():flag.unlink()
                self.start();self.good(self.rpc(**q));self.assertTrue(self.rpc(**q)['replayed']);self.stop();after=ns.inspect(self.data/'hive_kv',73);self.assertEqual(after['counter_digest'],before['counter_digest']);self.assertEqual(after['physical_digest'],before['physical_digest'])
    def test_maximum_raw_names_request_bounds_and_explicit_conditions(self):
        self.start(initialize=True);root=self.boot();p=self.create('p',root,b'p','directory');n=b'\xff'*255;m=b'\xfe'*255
        f=self.create('f',root,n);v=self.create('v',p,m,'symlink')
        for fields,outcome in [(dict(expected_parent_generation=999),65542),(dict(expected_child_origin_volume_id=1,expected_child_inode_id=999),65554),(dict(expected_child_generation=999),65547)]:
            self.assertEqual(self.remove(str(outcome),root,n,**fields)['outcome'],outcome)
        self.assertEqual(self.remove('bad-parent',(1,999),n)['outcome'],65540);self.assertEqual(self.remove('notdir',f,n)['outcome'],65541)
        self.assertEqual(self.replace('noop-dest-guard',root,n,root,n,destination_presence='absent')['outcome'],65560)
        r=self.replace('x'*128,root,n,p,m,destination_presence='present',expected_destination_origin_volume_id=v[0],expected_destination_inode_id=v[1],expected_destination_generation=1);self.good(r);self.assertEqual(r['relationship_generation'],2)
        self.good(self.remove('u'*128,p,m,expected_child_origin_volume_id=f[0],expected_child_inode_id=f[1],expected_child_generation=self.inode(f)['generation']))
        self.assertEqual(self.child(p,m)['status'],-2);self.assertEqual(self.state(f)['lifecycle'],'retained-unlinked')
        d=self.create('max-dir',root,n,'directory');self.good(self.remove('d'*128,root,n,True));self.assertIsNone(self.inode(d)['parent'])
        other=self.rpc('fs_volume_create',request_id='other-volume',**CREATED);g=self.create('g',root,b'g');self.assertEqual(self.replace('foreign',root,b'g',(other['volume_id'],11),b'g')['outcome'],65549)
        self.assertEqual(self.remove('too-long-id'*20,root,b'g')['status'],-22)
        self.stop()
    def test_actual_old_loader_rejects_new_history_with_only_v1_active_records(self):
        with patch.object(single,'BINARY',OLD):
            self.start(initialize=True);root=self.boot();f=self.create('f',root,b'f');v=self.create('v',root,b'v');self.good(self.link('alias',f,root,b'alias'));self.good(self.link('v-alias',v,root,b'v-alias'));self.stop()
        self.start();self.good(self.remove('remove',root,b'alias'));self.stop()
        old=subprocess.run([OLD,f'--config={self.path}'],capture_output=True,timeout=10);self.assertNotEqual(old.returncode,0);self.assertIn(b'unsupported command',old.stderr)
        self.start();self.good(self.replace('replace',root,b'f',root,b'v'));self.stop()
        old=subprocess.run([OLD,f'--config={self.path}'],capture_output=True,timeout=10);self.assertNotEqual(old.returncode,0);self.assertIn(b'unsupported command',old.stderr)
    def test_actual_accepted_binary_upgrade_replay_and_compacted_refusal(self):
        with patch.object(single,'BINARY',OLD):self.start(initialize=True);root=self.boot();f=self.create('f',root,b'f');d=self.create('d',root,b'd','directory');v=self.create('v',root,b'v','symlink');self.stop()
        earlier=self.root/'earlier';shutil.copytree(self.data/'hive_kv',earlier)
        self.start();self.good(self.remove('unlink',root,b'f'));self.good(self.remove('rmdir',root,b'd',True));s=self.create('s',root,b's');self.good(self.replace('replace',root,b's',root,b'v'));self.stop()
        old=subprocess.run([OLD,f'--config={self.path}'],capture_output=True,timeout=10);self.assertNotEqual(old.returncode,0);self.assertIn(b'recovery refused',old.stderr)
        shutil.rmtree(self.data/'hive_kv');shutil.copytree(earlier,self.data/'hive_kv');self.start();self.assertEqual(self.state(f)['lifecycle'],'retained-unlinked');self.assertEqual(self.state(d)['lifecycle'],'retained-unlinked');self.assertEqual(self.state(v)['lifecycle'],'retained-unlinked');self.assertTrue(self.remove('unlink',root,b'f')['replayed']);self.checkpoint();self.stop()
        old=subprocess.run([OLD,f'--config={self.path}'],capture_output=True,timeout=10);self.assertNotEqual(old.returncode,0);self.assertIn(b'recovery refused',old.stderr);self.start();self.assertEqual(self.state(v)['lifecycle'],'retained-unlinked');self.stop()
for method in dir(ns.SingleNamespace):
    if method.startswith('test_') and method not in vars(SingleLifecycle):setattr(SingleLifecycle,method,None)

class ClusterLifecycle(ns.ClusterNamespace):
    def remove(self,node,id,p,n,dir=False,**fields):return self.rpc(node,**remove_request(id,p,n,dir,**fields))
    def replace(self,node,id,sp,sn,dp,dn,**fields):return self.rpc(node,**replace_request(id,sp,sn,dp,dn,**fields))
    def test_serialized_races_and_authoritative_read_visibility(self):
        leader=self.start_all();root=self.boot(leader);a=self.create(leader,'a',root,b'a','directory');b=self.create(leader,'b',root,b'b','directory')
        def pair(one,two):
            with ThreadPoolExecutor(max_workers=2) as pool:return [x.result(timeout=15) for x in (pool.submit(one),pool.submit(two))]
        for mode in ('link','rename','attr'):
            f=self.create(leader,'f-'+mode,root,mode.encode())
            other=(lambda:self.link(leader,'link-race',f,a,b'alias')) if mode=='link' else (lambda:self.rename(leader,'rename-race',root,b'rename',a,b'moved')) if mode=='rename' else (lambda:self.rpc(leader,**ns.attribute('attr-race',f,2,uid=5)))
            race=pair(lambda:self.remove(leader,'remove-'+mode,root,mode.encode()),other);self.assertTrue(all(r['status']==0 for r in race));self.assertIn(race[0]['outcome'],(0,65553))
        f=self.create(leader,'aliases',root,b'aliases');self.good(self.link(leader,'second',f,a,b'alias'))
        race=pair(lambda:self.remove(leader,'last1',root,b'aliases'),lambda:self.remove(leader,'last2',a,b'alias'));[self.good(r) for r in race];self.assertEqual(self.inode(leader,f)['ordinary_links'],0)
        d=self.create(leader,'empty',root,b'empty','directory')
        race=pair(lambda:self.remove(leader,'rmdir-create',root,b'empty',True),lambda:self.rpc(leader,'fs_create',request_id='create-rmdir',parent_origin_volume_id=d[0],parent_inode_id=d[1],name_hex='78',type='file',**CREATED));self.assertEqual(sum(r['outcome']==0 for r in race),1);self.assertTrue(all(r['outcome'] in (0,65557,65558) for r in race))
        for i in range(12):
            s=self.create(leader,f's{i}',root,f's{i}'.encode());self.create(leader,f'v{i}',a,f'v{i}'.encode())
            race=pair(lambda:self.replace(leader,f'replace{i}',root,f's{i}'.encode(),a,f'v{i}'.encode()),lambda:self.link(leader,f'link{i}',s,b,f'l{i}'.encode()));[self.good(r) for r in race]
        x=self.create(leader,'x',root,b'x');y=self.create(leader,'y',root,b'y');z=self.create(leader,'z',a,b'z')
        race=pair(lambda:self.replace(leader,'compete-x',root,b'x',a,b'z',destination_presence='present',expected_destination_origin_volume_id=z[0],expected_destination_inode_id=z[1]),lambda:self.replace(leader,'compete-y',root,b'y',a,b'z',destination_presence='present',expected_destination_origin_volume_id=z[0],expected_destination_inode_id=z[1]));self.assertEqual(sorted(r['outcome'] for r in race),[0,65560])
        vacant=self.create(leader,'vacant',root,b'vacant');fresh=self.create(leader,'fresh',root,b'fresh')
        race=pair(lambda:self.replace(leader,'replace-create',root,b'fresh',a,b'vacancy',destination_presence='absent'),lambda:self.rpc(leader,'fs_create',request_id='create-replace',parent_origin_volume_id=a[0],parent_inode_id=a[1],name_hex=b'vacancy'.hex(),type='file',**CREATED));self.assertEqual(sum(r['outcome']==0 for r in race),1)
        e=self.create(leader,'removable',root,b'removable','directory')
        race=pair(lambda:self.remove(leader,'remove-move',root,b'removable',True),lambda:self.rename(leader,'move-remove',root,b'removable',a,b'removable'));self.assertEqual(sorted(r['outcome'] for r in race),[0,65553])
        source=b'z'
        def updates():
            for i in range(20):
                new=f'new{i}'.encode();self.create(leader,f'new{i}',a,new);self.good(self.replace(leader,f'update{i}',a,source,a,new));self.good(self.rename(leader,f'back{i}',a,new,a,source))
        def reads():
            for _ in range(40):
                q=self.rpc(leader,'fs_child_get',parent_origin_volume_id=a[0],parent_inode_id=a[1],name_hex=source.hex());self.assertIn(q['status'],(0,-2));
                if not q['status']:self.assertEqual(q['lifecycle'],'active')
        pair(updates,reads)
    def test_failover_quorum_retained_checkpoint_transfer_and_physical_preservation(self):
        leader=self.start_all(faults=True);root=self.boot(leader);f=self.create(leader,'f',root,b'f');d=self.create(leader,'d',root,b'd','directory');flag=self.root/f'crash-{leader}';flag.write_text('committed_before_apply')
        with self.assertRaises((EOFError,OSError)):self.remove(leader,'committed',root,b'f')
        self.assertEqual(self.processes[leader].wait(timeout=12),-9);flag.unlink();new=self.leader(exclude=[leader]);self.assertTrue(self.remove(new,'committed',root,b'f')['replayed']);self.launch(leader,fault=self.faultable(leader));self.wait(lambda:self.rpc(leader,'raft_status')['ready'],'recovered voter')
        follower=next(n for n in (1,2,3) if n!=new);self.assertEqual(self.remove(follower,'no',root,b'd',True)['status'],-11)
        self.network.isolate([new]);replacement=self.leader(exclude=[new]);self.good(self.remove(replacement,'quorum',root,b'd',True));self.assertNotEqual(self.replace(new,'no-quorum',root,b'd',root,b'x')['status'],0);self.network.isolate([]);self.replicated(self.rpc(replacement,'raft_status')['committed'])
        follower=next(n for n in (1,2,3) if n!=replacement)
        # Persistent follower and leader application errors remain fail-stop and recover original results.
        f=self.create(replacement,'fault-follower',root,b'fault-follower');marker=self.root/f'failure-{follower}';marker.write_text('after');self.good(self.remove(replacement,'follower-unlink',root,b'fault-follower'));self.assertEqual(self.processes[follower].wait(timeout=12),74);marker.unlink();self.launch(follower,fault=self.faultable(follower));self.wait(lambda:self.rpc(follower,'raft_status')['ready'],'follower recovered');f=self.create(replacement,'fault-f',root,b'fault-f')
        marker=self.root/f'failure-{replacement}';marker.write_text('before')
        with self.assertRaises((EOFError,OSError)):self.remove(replacement,'fault-unlink',root,b'fault-f')
        self.assertEqual(self.processes[replacement].wait(timeout=12),74);marker.unlink();current=self.leader(exclude=[replacement]);self.assertTrue(self.remove(current,'fault-unlink',root,b'fault-f')['replayed']);self.launch(replacement);self.wait(lambda:self.rpc(replacement,'raft_status')['ready'],'former leader recovered')
        handles={}
        for n in self.ports:
            handles[n]=self.rpc(n,'fragment_allocate')['fragment_id'];data=f'local{n}'.encode()
            with socket.create_connection(('127.0.0.1',self.ports[n][1])) as peer:peer.sendall(struct.pack('!IIQI',n,0,handles[n],len(data))+data)
            self.wait(lambda:self.fragment_fetch(n,handles[n])==data,'fragment stored')
        current=self.leader();lag=next(n for n in (1,2,3) if n!=current);self.stop(lag,crash=True);self.stop(4,crash=True)
        for i in range(140):
            f=self.create(current,'ret'+str(i),root,f'r{i}'.encode());last=self.remove(current,'remove'+str(i),root,f'r{i}'.encode());self.good(last)
        r=self.rpc(current,'raft_checkpoint');self.wait(lambda:self.rpc(current,'raft_status')['snapshot_index']>=r['index'],'retained checkpoint')
        self.launch(lag);self.launch(4);self.replicated(last['index']);self.wait(lambda:all(self.rpc(n,'raft_status')['snapshot_index']>=last['index'] for n in (lag,4)),'retained checkpoint install')
        for n in self.ports:self.assertEqual(self.fragment_fetch(n,handles[n]),f'local{n}'.encode());self.stop(n)
        states=[ns.inspect(self.root/f'n{n}'/'hive_kv',117) for n in self.ports];self.assertTrue(all(x['inodes']==states[0]['inodes'] for x in states))
        for n in self.ports:self.launch(n)
        current=self.leader();self.assertEqual(self.inode(current,f)['ordinary_links'],0);self.assertTrue(self.remove(current,'remove139',root,b'r139')['replayed'])
    def test_actual_majority_ack_before_leader_local_write_completion(self):
        original=self.faultable
        self.faultable=lambda n:dict(original(n),HG_TEST_RAFT_DELAY_FILE=str(self.root/f'delay-{n}'))
        leader=self.start_all(faults=True);root=self.boot(leader);f=self.create(leader,'f',root,b'f');v=self.create(leader,'v',root,b'v');d=self.create(leader,'d',root,b'd','directory')
        flag=self.root/f'delay-{leader}';flag.write_text('delay')
        r=self.replace(leader,'delayed-replace',root,b'f',root,b'v');self.good(r)
        r=self.remove(leader,'delayed-unlink',root,b'v');self.good(r)
        r=self.remove(leader,'delayed-rmdir',root,b'd',True);self.good(r);flag.unlink();self.replicated(r['index'])
        self.assertIsNone(self.processes[leader].poll());self.assertEqual(self.inode(leader,f)['ordinary_links'],0);self.assertEqual(self.inode(leader,v)['ordinary_links'],0)
        for log in self.logs:log.flush()
        text=''.join((self.root/path.name).read_text() for path in self.root.glob('node*-log*'))
        self.assertTrue('completion delayed' in text,'real local completion delay was not exercised');self.assertTrue('phase=durable_ack_deferred' in text,'no durable acknowledgment deferral observed')
    def test_actual_old_peer_isolation_and_same_store_upgrade(self):
        self.launch(1,initialize=True);self.launch(2,initialize=True)
        with patch.object(cluster,'BINARY',OLD):self.launch(3,initialize=True)
        self.launch(4,initialize=True);leader=self.leader(exclude=[3]);boot=self.rpc(leader,'fs_bootstrap',request_id='b',**CREATED);self.assertEqual(boot['outcome'],0);root=(boot['volume_id'],11);f=self.create(leader,'f',root,b'f');r=self.remove(leader,'remove',root,b'f');self.good(r);self.replicated(r['index'],nodes=[1,2,4]);self.assertFalse(self.rpc(3,'raft_status')['ready']);self.stop(3);self.launch(3);self.replicated(r['index'])
for method in dir(ns.ClusterNamespace):
    if method.startswith('test_') and method not in vars(ClusterLifecycle):setattr(ClusterLifecycle,method,None)
if __name__=='__main__':unittest.main(verbosity=2)
