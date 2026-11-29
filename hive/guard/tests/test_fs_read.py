"""Real authoritative roots/reads, separate explicitly seeded enumeration fixtures."""
import os
import subprocess
import time
import unittest
from concurrent.futures import ThreadPoolExecutor
import test_raft_integration as single
import test_cluster_integration as cluster

ATTR=dict(created_seconds=1700000000,created_nanoseconds=123456789)
FIXTURE=os.environ['HG_FS_READ_FIXTURE']

class SingleReads(single.RealRaft):
    def bootstrap(self):
        result=self.rpc('fs_bootstrap',request_id='bootstrap',**ATTR)
        self.assertEqual((result['status'],result['outcome']),(0,0));return result['volume_id']
    def object(self,origin,inode=11):return self.rpc('fs_object_get',origin_volume_id=origin,inode_id=inode)
    def page(self,origin=1,inode=11,**fields):return self.rpc('fs_dir_list',parent_origin_volume_id=origin,parent_inode_id=inode,**fields)
    def checkpoint(self):
        result=self.rpc('raft_checkpoint');self.assertEqual(result['status'],0)
        until=time.monotonic()+12
        while time.monotonic()<until:
            if self.rpc('raft_status')['snapshot_index']>=result['index']:return
            time.sleep(.03)
        self.fail('no persisted checkpoint')
    def edit(self,operation):
        result=subprocess.run([FIXTURE,operation,str(self.data/'hive_kv')],capture_output=True,timeout=10)
        self.assertEqual(result.returncode,0,result.stderr)
    def test_real_unattached_roots_lookup_and_read_only_namespace(self):
        self.start(initialize=True)
        self.assertEqual(self.rpc('fs_anchor_get')['status'],-61)
        self.assertEqual(self.object(1)['status'],-2)
        self.assertEqual(self.page()['status'],-2)
        self.bootstrap();second=self.rpc('fs_volume_create',request_id='unattached',**ATTR);self.assertEqual(second['outcome'],0)
        before=self.rpc('metadata_digest');barrier_before=self.rpc('raft_status')['applied']
        for origin in (1,2):
            result=self.object(origin);self.assertEqual(result['status'],0,result)
            self.assertEqual(result['consistency'],'linearizable');self.assertEqual(result['inode']['oid'],dict(origin_volume_id=origin,inode_id=11))
            self.assertEqual(result['inode']['parent'],result['inode']['oid']);self.assertEqual(result['inode']['ordinary_links'],0)
            volume=self.rpc('fs_volume_get',volume_id=origin);self.assertEqual(volume['volume']['root'],result['inode']['oid'])
            page=self.page(origin);self.assertEqual((page['status'],page['entries'],page['has_more'],page['cursor']),(0,[],False,''))
        self.assertEqual(self.rpc('fs_anchor_get')['anchor']['root']['origin_volume_id'],1)
        self.assertEqual(self.rpc('fs_child_get',parent_origin_volume_id=1,parent_inode_id=11,name_hex='61')['status'],-2)
        self.assertEqual(self.rpc('metadata_digest'),before)
        self.assertGreater(self.rpc('raft_status')['applied'],barrier_before)
        self.stop();self.start();self.assertEqual(self.object(2)['status'],0);self.checkpoint();self.stop(crash=True);self.start()
        self.assertEqual(self.object(2)['inode']['oid']['origin_volume_id'],2);self.stop()
    def test_request_bounds_and_unsupported_cases(self):
        self.start(initialize=True);self.bootstrap();before=self.rpc('metadata_digest')
        invalid=[('fs_object_get',dict(origin_volume_id=0,inode_id=11)),('fs_object_get',dict(origin_volume_id=1,inode_id=10)),
            ('fs_object_get',dict(origin_volume_id='1',inode_id=11)),('fs_volume_get',dict(volume_id=0)),('fs_anchor_get',dict(key='raw')),
            ('fs_child_get',dict(parent_origin_volume_id=1,parent_inode_id=11,name_hex='00')),
            ('fs_child_get',dict(parent_origin_volume_id=1,parent_inode_id=11,name_hex='2e2e')),
            ('fs_child_get',dict(parent_origin_volume_id=1,parent_inode_id=11,name_hex='ff'*256)),
            ('fs_child_get',dict(parent_origin_volume_id=1,parent_inode_id=11,name_hex='g0')),
            ('fs_dir_list',dict(parent_origin_volume_id=1,parent_inode_id=11,limit=9)),
            ('fs_dir_list',dict(parent_origin_volume_id=1,parent_inode_id=11,byte_limit=639)),
            ('fs_dir_list',dict(parent_origin_volume_id=1,parent_inode_id=11,cursor='aa'*362)),
            ('fs_dir_list',dict(parent_origin_volume_id=1,parent_inode_id=11,extended=True))]
        for op,fields in invalid:self.assertNotEqual(self.rpc(op,**fields)['status'],0,(op,fields))
        self.assertEqual(self.object(999)['status'],-2)
        for op in ('put_inode','create_file','create_directory','rename','unlink','hard_link','junction','raw_get','iterate','allocation_fixture'):
            self.assertEqual(self.rpc(op)['status'],-95,op)
        self.assertEqual(self.rpc('metadata_digest'),before);self.stop()
    def test_fixture_child_enumeration_cursors_generation_and_restart(self):
        self.start(initialize=True);self.put();self.stop();self.edit('seed');self.start()
        child=self.rpc('fs_child_get',parent_origin_volume_id=1,parent_inode_id=11,name_hex='61')
        alias=self.rpc('fs_child_get',parent_origin_volume_id=1,parent_inode_id=12,name_hex=b'alias'.hex())
        self.assertEqual(child['inode']['oid'],alias['inode']['oid']);self.assertEqual(child['inode']['oid'],dict(origin_volume_id=1,inode_id=13))
        self.assertEqual(self.object(2,13)['inode']['oid']['origin_volume_id'],2)
        self.assertEqual(self.page(1,13)['status'],-20)
        seen=[];cursor='';first=None
        while True:
            page=self.page(limit=2,byte_limit=640,cursor=cursor);self.assertEqual(page['status'],0,page)
            self.assertLessEqual(page['entries_bytes'],640);self.assertLess(len(str(page)),4096)
            if first is None:first=page
            seen.extend(bytes.fromhex(e['name_hex']) for e in page['entries'])
            if not page['has_more']:break
            cursor=page['cursor']
        expected=[b'Z',b'a',b'a\x01',b'aa',b'a\x80',b'dir',b'\x80',b'\xff'*255]
        self.assertEqual(seen,expected)
        self.assertEqual(self.page(2,cursor=first['cursor'])['status'],-18)
        bad=first['cursor'][:-2]+'00';self.assertNotEqual(self.page(cursor=bad)['status'],0)
        self.stop();self.start();self.assertEqual(self.page(cursor=first['cursor'])['status'],0)
        self.stop();self.edit('generation');self.start();self.assertEqual(self.page(cursor=first['cursor'])['status'],-116)
        self.stop()
    def test_fresh_same_numeric_cluster_rejects_prior_cursor(self):
        self.start(initialize=True);self.put();self.stop();self.edit('seed');self.start()
        cursor=self.page(limit=1)['cursor'];self.stop()
        # New independently initialized, isolated group with the same numeric IDs
        # and endpoints must not accept the previous group's cursor.
        original=self.data;self.data=self.root/'fresh';self.sock=self.data/'guard.sock'
        self.config.update(data_dir=str(self.data),guard_socket=str(self.sock));self.path.write_text(__import__('json').dumps(self.config))
        self.start(initialize=True);self.put();self.stop();self.edit('seed');self.start()
        self.assertEqual(self.page(cursor=cursor)['status'],-18);self.stop()
    def test_read_timeout_keeps_late_callback_owned_and_namespace_unchanged(self):
        self.config['raft_request_timeout_ms']=100
        self.path.write_text(__import__('json').dumps(self.config))
        self.start(initialize=True);self.bootstrap();before=self.rpc('metadata_digest');self.stop()
        self.start(fault={'HG_TEST_FS_READ_DELAY':'1'})
        response=self.object(1);self.assertEqual(response['status'],-110);self.assertNotIn('inode',response)
        time.sleep(.65);self.assertEqual(self.rpc('metadata_digest'),before);self.stop()
        self.config['raft_request_timeout_ms']=3000;self.path.write_text(__import__('json').dumps(self.config))
        self.start();self.assertEqual(self.object(1)['status'],0);self.stop()
    def test_read_io_and_corruption_fail_stop_without_metadata_change(self):
        self.start(initialize=True);self.bootstrap();before=self.rpc('metadata_digest');self.stop()
        for failure in ('io','corrupt'):
            self.start(fault={'HG_TEST_FS_READ_FAILURE':failure})
            with self.assertRaises((OSError,EOFError)):self.object(1)
            self.assertEqual(self.process.wait(timeout=10),74)
            self.start();self.assertEqual(self.rpc('metadata_digest'),before);self.assertEqual(self.object(1)['status'],0);self.stop()

for name in vars(single.RealRaft):
    if name.startswith('test_'):setattr(SingleReads,name,None)

class ClusterReads(cluster.Cluster):
    count=4
    def object(self,node,volume):return self.rpc(node,'fs_object_get',origin_volume_id=volume,inode_id=11)
    def create(self,node,identity):
        result=self.rpc(node,'fs_volume_create',request_id=identity,**ATTR);self.assertEqual((result['status'],result['outcome']),(0,0),result);return result
    def test_leader_barriers_quorum_loss_and_replacement(self):
        leader=self.start_all();boot=self.rpc(leader,'fs_bootstrap',request_id='boot',**ATTR);self.assertEqual(boot['outcome'],0);self.replicated(boot['index'])
        follower=next(n for n in self.ports if n!=leader)
        self.assertEqual(self.object(follower,1)['status'],-11)
        self.assertEqual(self.rpc(follower,'fs_anchor_get')['status'],-11)
        before=self.rpc(leader,'metadata_digest');self.assertEqual(self.object(leader,1)['status'],0);self.assertEqual(self.rpc(leader,'metadata_digest'),before)
        self.network.isolate([leader])
        with ThreadPoolExecutor(max_workers=2) as pool:
            unavailable=pool.submit(self.object,leader,1);new=self.leader(exclude=[leader]);self.assertEqual(self.object(new,1)['status'],0)
            self.assertNotEqual(unavailable.result(timeout=8)['status'],0)
        self.network.isolate([]);last=self.create(new,'after-heal');self.replicated(last['index']);self.assertEqual(self.object(new,last['volume_id'])['status'],0)
        with ThreadPoolExecutor(max_workers=6) as pool:
            futures=[pool.submit(self.create,new,f'parallel-{i}') if i%2 else pool.submit(self.object,new,1) for i in range(20)]
            results=[f.result(timeout=15) for f in futures]
        self.assertTrue(all(r['status']==0 for r in results))
    def test_fixture_cursor_continues_on_replacement_leader(self):
        leader=self.start_all();first=self.put(leader);self.replicated(first['index'])
        for node in self.ports:self.stop(node)
        for node in self.ports:
            seeded=subprocess.run([FIXTURE,'seed',str(self.root/f'n{node}'/'hive_kv'),'117'],capture_output=True,timeout=10)
            self.assertEqual(seeded.returncode,0,seeded.stderr);self.launch(node)
        leader=self.leader()
        page=self.rpc(leader,'fs_dir_list',parent_origin_volume_id=1,parent_inode_id=11,limit=2)
        self.assertEqual(page['status'],0);self.assertTrue(page['has_more']);self.stop(leader,crash=True)
        replacement=self.leader(exclude=[leader])
        resumed=self.rpc(replacement,'fs_dir_list',parent_origin_volume_id=1,parent_inode_id=11,limit=2,cursor=page['cursor'])
        self.assertEqual(resumed['status'],0,resumed)
        self.assertEqual([bytes.fromhex(e['name_hex']) for e in resumed['entries']],[b'a\x01',b'aa'])
        self.launch(leader)
    def test_reads_after_checkpoint_catchup_and_eligible_leader_transition(self):
        leader=self.start_all();boot=self.rpc(leader,'fs_bootstrap',request_id='boot',**ATTR);self.assertEqual(boot['outcome'],0);self.replicated(boot['index'])
        voter=next(n for n in (1,2,3) if n!=leader);self.stop(voter,crash=True);self.stop(4,crash=True)
        for i in range(140):last=self.create(leader,f'checkpoint-{i}')
        request=self.rpc(leader,'raft_checkpoint');self.assertEqual(request['status'],0)
        self.wait(lambda:self.rpc(leader,'raft_status')['snapshot_index']>=request['index'],'durable checkpoint')
        self.launch(voter);self.launch(4);self.replicated(last['index'])
        self.wait(lambda:all(self.rpc(n,'raft_status')['snapshot_index']>=last['index'] for n in (voter,4)),'voter and learner checkpoint install')
        self.assertEqual(self.object(4,last['volume_id'])['status'],-11)
        self.stop(leader,crash=True);replacement=self.leader(exclude=[leader]);self.assertIn(replacement,(1,2,3))
        result=self.object(replacement,last['volume_id']);self.assertEqual(result['status'],0);self.assertEqual(result['inode']['oid']['origin_volume_id'],last['volume_id'])
        self.launch(leader);self.replicated(last['index'])
        for node in self.ports:self.stop(node)
        for node in self.ports:self.launch(node)
        leader=self.leader();self.assertEqual(self.object(leader,last['volume_id'])['status'],0)

for name in vars(cluster.Cluster):
    if name.startswith('test_'):setattr(ClusterReads,name,None)
if __name__=='__main__':unittest.main(verbosity=2)
