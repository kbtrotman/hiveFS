"""Real allocation commands/libraft/RocksDB; only the RPC exposure is test-only."""
import os
import socket
import struct
import unittest
from concurrent.futures import ThreadPoolExecutor
from unittest.mock import patch
import test_raft_integration as base
from test_raft_integration import RealRaft
from test_cluster_integration import Cluster
MAX=(1<<64)-1
class SingleAllocation(RealRaft):
    def allocate(self,identity,volume=1,count=1,kind=2):
        return self.rpc('allocation_fixture',request_id=identity,kind=kind,volume=volume,count=count)
    def test_scopes_replay_restart_and_unsigned(self):
        self.start(initialize=True)
        self.assertEqual(self.allocate('volume',0,2,1)['first'],1)
        self.assertEqual(self.allocate('first',7,3)['first'],12)
        self.assertEqual(self.allocate('other',8)['first'],12)
        self.assertTrue(self.allocate('first',7,3)['replayed'])
        self.assertEqual(self.allocate('first',8,3)['outcome'],6)
        self.assertEqual(self.allocate('first',7,2)['outcome'],6)
        self.assertEqual(self.allocate('huge',9,1<<63)['first'],12)
        self.assertEqual(self.allocate('unsigned',9)['first'],12+(1<<63))
        self.stop(crash=True);self.start()
        self.assertEqual(self.allocate('next',7)['first'],15)
        self.assertEqual(self.allocate('volume-next',0,1,1)['first'],3)
        self.assertTrue(self.allocate('first',7,3)['replayed']);self.stop()
    def test_exhaustion_and_invalid_requests(self):
        self.start(initialize=True)
        self.assertEqual(self.allocate('vol-exhaust',0,MAX,1)['first'],1)
        self.assertEqual(self.allocate('vol-overflow',0,1,1)['outcome'],4)
        self.assertEqual(self.allocate('inode-exhaust',10,MAX-11)['first'],12)
        self.assertEqual(self.allocate('inode-overflow',10)['outcome'],4)
        before=self.rpc('metadata_digest')
        for volume,count,kind in ((0,1,2),(1,1,1),(1,0,2),(1,1,3)):
            self.assertNotEqual(self.allocate('invalid',volume,count,kind)['status'],0)
        self.assertEqual(self.rpc('metadata_digest'),before)
        self.stop();self.start()
        self.assertTrue(self.allocate('vol-exhaust',0,MAX,1)['replayed'])
        self.assertEqual(self.allocate('still-full',10)['outcome'],4);self.stop()
    def test_conflicting_request_does_not_allocate_another_scope(self):
        self.start(initialize=True)
        self.assertEqual(self.allocate('original',55,2)['first'],12)
        self.assertEqual(self.allocate('original',56,2)['outcome'],6)
        self.assertEqual(self.allocate('new-scope',56,2)['first'],12)
        self.assertEqual(self.allocate('continue',55)['first'],14)
        self.stop()
    def test_uncertain_persistence_and_crash_replay(self):
        self.start(initialize=True);self.allocate('base',99)
        for i,when in enumerate(('before','after','kill-before','kill-after')):
            self.stop()
            flag=self.root/'crash-allocation'
            fault={'HG_TEST_WRITE_FAILURE':when} if not when.startswith('kill') else {'HG_TEST_CRASH_PHASE_FILE':str(flag)}
            self.start(fault=fault)
            if when.startswith('kill'):flag.write_text('before_rocksdb' if when=='kill-before' else 'rocksdb_applied')
            with self.assertRaises((OSError,EOFError)):self.allocate('fault-'+when,100+i,3)
            self.assertEqual(self.process.wait(timeout=10),-9 if when.startswith('kill') else 74)
            flag.unlink(missing_ok=True)
            self.start();r=self.allocate('fault-'+when,100+i,3)
            self.assertTrue(r['replayed']);self.assertEqual(r['first'],12)
            self.assertEqual(self.allocate('next-'+when,100+i)['first'],15)
        self.stop()
    def test_normal_daemon_has_no_logical_allocation_endpoint(self):
        with patch.object(base,'BINARY',os.environ['NORMAL_HIVE_GUARD_BINARY']):self.start(initialize=True)
        before=self.rpc('metadata_digest')
        for op in ('allocation_fixture','allocate_inode','allocate_volume','reserve_ids'):
            self.assertEqual(self.rpc(op,request_id='no',kind=2,volume=1,count=1)['status'],-95)
        self.assertEqual(self.rpc('metadata_digest'),before);self.stop()
class ClusterAllocation(Cluster):
    count=4
    def allocate(self,node,identity,volume=1,count=1,kind=2):
        return self.rpc(node,'allocation_fixture',request_id=identity,kind=kind,volume=volume,count=count)
    def success(self,result):
        self.assertEqual((result['status'],result.get('outcome')),(0,0),result);return result
    def checkpoint(self,node):
        result=self.rpc(node,'raft_checkpoint');self.assertEqual(result['status'],0)
        self.wait(lambda:self.rpc(node,'raft_status')['snapshot_index']>=result['index'],'durable checkpoint')
    def test_concurrent_scoped_reservations(self):
        leader=self.start_all()
        with ThreadPoolExecutor(max_workers=8) as pool:results=list(pool.map(lambda i:self.allocate(leader,f'same-{i}',40,2),range(24)))
        for result in results:self.success(result)
        self.assertEqual(sorted(r['first'] for r in results),list(range(12,60,2)))
        with ThreadPoolExecutor(max_workers=8) as pool:other=list(pool.map(lambda i:self.allocate(leader,f'multi-{i}',50+i%4),range(32)))
        for result in other:self.success(result)
        for volume in range(4):self.assertEqual(sorted(other[i]['first'] for i in range(32) if i%4==volume),list(range(12,20)))
        self.replicated(max(r['index'] for r in results+other))
    def test_leader_change_retries_and_restart(self):
        old=self.start_all();first=self.success(self.allocate(old,'original',70,4));self.replicated(first['index'])
        self.stop(old,crash=True);new=self.leader(exclude=[old])
        retry=self.success(self.allocate(new,'original',70,4));self.assertTrue(retry['replayed']);self.assertEqual(retry['original_index'],first['index'])
        self.assertEqual(self.allocate(new,'original',71,4)['outcome'],6)
        last=self.success(self.allocate(new,'continued',70));self.assertEqual(last['first'],16)
        self.launch(old);self.replicated(last['index'])
        for node in self.ports:self.stop(node)
        for node in self.ports:self.launch(node)
        leader=self.leader();last=self.success(self.allocate(leader,'after-restart',70));self.assertEqual(last['first'],17);self.replicated(last['index'])
    def test_no_success_without_quorum(self):
        old=self.start_all();self.success(self.allocate(old,'initial',80));self.network.isolate([old])
        with ThreadPoolExecutor(max_workers=2) as pool:
            minority=pool.submit(self.allocate,old,'partition',81)
            new=self.leader(exclude=[old]);winner=self.success(self.allocate(new,'partition',82))
            self.assertNotEqual(minority.result(timeout=8)['status'],0)
        self.network.isolate([]);self.replicated(winner['index'])
        self.assertTrue(self.allocate(new,'partition',82)['replayed']);self.assertEqual(self.allocate(new,'partition',81)['outcome'],6)
        last=self.success(self.allocate(new,'after-quorum',82));self.assertEqual(last['first'],13);self.replicated(last['index'])
    def snapshot_case(self,voter=False):
        leader=self.start_all(faults=True);expected={}
        for node in self.ports:
            expected[node]=f'local only {node}'.encode()*100
            self.assertEqual(self.rpc(node,'fragment_allocate')['fragment_id'],(node<<32)|1)
            with socket.create_connection(('127.0.0.1',self.ports[node][1])) as peer:peer.sendall(struct.pack('!IIQI',node,0,42,len(expected[node]))+expected[node])
            self.wait(lambda:self.fragment_fetch(node,42)==expected[node],'initial physical data')
        first=self.success(self.allocate(leader,'checkpoint-first',777,2));self.replicated(first['index'])
        victim=next(n for n in (1,2,3) if n!=leader) if voter else 4
        self.network.isolate([victim]);self.stop(victim,crash=True)
        for i in range(140):last=self.success(self.allocate(leader,f'checkpoint-{i}',777))
        self.checkpoint(leader);live=[n for n in self.ports if n!=victim]
        self.wait(lambda:all(self.rpc(n,'raft_status')['snapshot_index']>=128 for n in live),'replica checkpoints')
        if not voter:(self.root/f'crash-{victim}').write_text('snapshot_before_install')
        self.network.isolate([]);self.launch(victim,fault=self.faultable(victim))
        if not voter:
            self.wait(lambda:self.processes[victim].poll() is not None,'interrupted installation');self.assertEqual(self.processes[victim].returncode,-9)
            (self.root/f'crash-{victim}').unlink();self.launch(victim,fault=self.faultable(victim))
        self.replicated(last['index']);self.wait(lambda:self.rpc(victim,'raft_status')['snapshot_index']>=last['index'],'installed counter checkpoint')
        retry=self.success(self.allocate(leader,'checkpoint-first',777,2));self.assertTrue(retry['replayed']);self.assertEqual(retry['first'],12)
        self.assertEqual(self.allocate(leader,'checkpoint-first',777,1)['outcome'],6)
        next_result=self.success(self.allocate(leader,'after-checkpoint',777));self.assertEqual(next_result['first'],last['first']+1);self.replicated(next_result['index'])
        for node in self.ports:
            self.assertEqual(self.fragment_fetch(node,42),expected[node]);self.assertEqual(self.rpc(node,'fragment_allocate')['fragment_id'],(node<<32)|2)
        self.stop(leader,crash=True);new=self.leader(exclude=[leader]);new_result=self.success(self.allocate(new,'after-checkpoint-failover',777))
        self.assertEqual(new_result['first'],next_result['first']+1);self.launch(leader);self.replicated(new_result['index'])
    def test_learner_checkpoint_restore_and_physical_isolation(self):self.snapshot_case()
    def test_voter_checkpoint_restore_and_counter_high_water(self):self.snapshot_case(True)
    def test_leader_and_follower_persistence_failures(self):
        self.start_all(faults=True)
        for j,(role,when) in enumerate((('follower','before'),('follower','after'),('leader','before'),('leader','after'))):
            leader=self.leader();victim=leader if role=='leader' else next(n for n in (1,2,3) if n!=leader)
            flag=self.root/f'failure-{victim}';flag.write_text(when);identity=f'{role}-{when}';volume=900+j
            try:result=self.allocate(leader,identity,volume,2)
            except (OSError,EOFError):result=None
            self.wait(lambda:self.processes[victim].poll() is not None,'persistence fail-stop');self.assertEqual(self.processes[victim].returncode,74)
            if role=='leader':self.assertTrue(result is None or result['status']!=0)
            flag.unlink();self.launch(victim,fault=self.faultable(victim));leader=self.leader()
            retried=self.success(self.allocate(leader,identity,volume,2));self.assertTrue(retried['replayed']);self.assertEqual(retried['first'],12)
            last=self.success(self.allocate(leader,'next-'+identity,volume));self.assertEqual(last['first'],14);self.replicated(last['index'])
for name in vars(RealRaft):
    if name.startswith('test_'):setattr(SingleAllocation,name,None)
for name in vars(Cluster):
    if name.startswith('test_'):setattr(ClusterAllocation,name,None)
del RealRaft,Cluster
if __name__=='__main__':unittest.main(verbosity=2)
