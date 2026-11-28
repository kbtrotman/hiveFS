"""Actual authoritative creation via real guard/libraft/RocksDB processes."""
import json
import os
import shutil
import signal
import socket
import struct
import subprocess
import time
import unittest
from concurrent.futures import ThreadPoolExecutor
from unittest.mock import patch
import test_raft_integration as single
import test_cluster_integration as cluster

OLD=os.environ['HG_S12B_BINARY']
STAGE0=os.environ['HG_STAGE0_BINARY']
INSPECT=os.environ['HG_FS_VOLUME_INSPECT']
ATTR=dict(created_seconds=1700000000,created_nanoseconds=123456789)
ALREADY=65537
NOT_INITIALIZED=65538
MAX=(1<<64)-1

def payload(bootstrap,request,**attrs):
    return dict(op='fs_bootstrap' if bootstrap else 'fs_volume_create',request_id=request,**(ATTR|attrs))

def observe(path,cluster_id):
    result=subprocess.run([INSPECT,str(path),str(cluster_id)],capture_output=True,timeout=20)
    if result.returncode:raise AssertionError(result.stderr.decode())
    return json.loads(result.stdout)

class SingleVolumes(single.RealRaft):
    def create(self,bootstrap,request,**attrs):return self.rpc(**payload(bootstrap,request,**attrs))
    def check(self,result):
        self.assertEqual((result['status'],result.get('outcome')),(0,0),result)
        self.assertEqual(result['root'],dict(origin_volume_id=result['volume_id'],inode_id=11));return result
    def checkpoint(self):
        result=self.rpc('raft_checkpoint');self.assertEqual(result['status'],0)
        until=time.monotonic()+12
        while time.monotonic()<until:
            if self.rpc('raft_status')['snapshot_index']>=result['index']:return
            time.sleep(.03)
        self.fail('no durable checkpoint')
    def test_explicit_contract_defaults_retries_and_attributes(self):
        # Normal daemon, no fixture bridge linked.
        with patch.object(single,'BINARY',os.environ['NORMAL_HIVE_GUARD_BINARY']):self.start(initialize=True)
        self.assertEqual(self.create(False,'early')['outcome'],NOT_INITIALIZED)
        first=self.check(self.create(True,'bootstrap'));self.assertEqual(first['volume_id'],1)
        early=self.create(False,'early');self.assertEqual(early['outcome'],NOT_INITIALIZED);self.assertTrue(early['replayed'])
        again=self.check(self.create(True,'bootstrap'));self.assertTrue(again['replayed']);self.assertEqual(again['original_index'],first['index'])
        self.assertEqual(self.create(True,'bootstrap',mode=0o700)['outcome'],6)
        self.assertEqual(self.create(False,'bootstrap')['outcome'],6)
        self.assertEqual(self.create(True,'independent')['outcome'],ALREADY)
        second=self.check(self.create(False,'additional',mode=0o700,uid=MAX>>32,gid=24,created_seconds=-(1<<63),created_nanoseconds=999999999))
        self.assertEqual(second['volume_id'],2)
        for op in ('create_file','create_directory','lookup','rename','hard_link','unlink','junction','reserve_ids','allocation_fixture'):
            self.assertEqual(self.rpc(op)['status'],-95,op)
        self.stop();view=observe(self.data/'hive_kv',73)
        self.assertEqual((view['volumes'],view['inodes'],view['anchors'],view['entries'],view['inode_counters'],view['governance']),(2,2,1,0,0,1))
        self.assertEqual(view['roots'][0],dict(volume=1,inode=11,mode=0o755,uid=0,gid=0,seconds=ATTR['created_seconds'],nanoseconds=ATTR['created_nanoseconds']))
        self.assertEqual(view['roots'][1]['seconds'],-(1<<63));self.assertEqual(view['roots'][1]['uid'],(1<<32)-1)
        self.start();self.assertTrue(self.create(False,'additional',mode=0o700,uid=MAX>>32,gid=24,created_seconds=-(1<<63),created_nanoseconds=999999999)['replayed']);self.stop()
    def test_allocated_gaps_exhaustion_and_business_results(self):
        self.start(initialize=True)
        gap=self.rpc('allocation_fixture',request_id='consumed',kind=1,volume=0,count=9);self.assertEqual(gap['first'],1)
        self.assertEqual(self.check(self.create(True,'governance'))['volume_id'],10)
        self.assertEqual(self.check(self.create(False,'extra'))['volume_id'],11)
        full=self.rpc('allocation_fixture',request_id='consume-rest',kind=1,volume=0,count=MAX-11);self.assertEqual(full['first'],12)
        self.assertEqual(self.create(False,'full')['outcome'],4);self.stop(crash=True);self.start()
        self.assertTrue(self.create(False,'full')['replayed']);self.stop();view=observe(self.data/'hive_kv',73)
        self.assertEqual((view['volumes'],view['governance'],view['volume_high_water'],view['inode_counters']),(2,10,MAX,0))
    def test_bootstrap_at_unsigned_maximum(self):
        self.start(initialize=True)
        consumed=self.rpc('allocation_fixture',request_id='almost-full',kind=1,volume=0,count=MAX-1)
        self.assertEqual(consumed['first'],1)
        result=self.check(self.create(True,'last-volume'));self.assertEqual(result['volume_id'],MAX)
        self.assertEqual(self.create(False,'no-more')['outcome'],4);self.stop()
        view=observe(self.data/'hive_kv',73);self.assertEqual((view['volumes'],view['governance'],view['volume_high_water']),(1,MAX,MAX))
    def test_invalid_request_fields_do_not_mutate(self):
        self.start(initialize=True);before=self.rpc('metadata_digest')
        invalid=[{},dict(created_seconds=0),dict(created_seconds=0,created_nanoseconds=1000000000),dict(ATTR,mode=0o100755),
                 dict(ATTR,uid=-1),dict(ATTR,uid=1<<32),dict(ATTR,gid=1.5),dict(ATTR,volume_id=90),dict(ATTR,cluster_id=74),
                 dict(ATTR,created_seconds=1<<63),dict(ATTR,created_seconds='1'),dict(ATTR,created_nanoseconds=-1),dict(ATTR,mode=1e2)]
        for attrs in invalid:self.assertNotEqual(self.rpc('fs_bootstrap',request_id='invalid',**attrs)['status'],0,attrs)
        self.assertEqual(self.rpc('metadata_digest'),before);self.stop()
    def test_crashes_and_uncertain_writes_recover_committed_creations(self):
        self.start(initialize=True);self.stop();flag=self.root/'crash-create'
        phases=('before_proposal','log_before_persist','log_persisted_before_commit','committed_before_apply','before_rocksdb','rocksdb_applied','before_response','response_sent')
        # Use exact repository event names; before-log and precommit cases can
        # have unknown outcomes. Resubmit the identical command after restart.
        for i,phase in enumerate(phases):
            self.start(fault={'HG_TEST_CRASH_PHASE_FILE':str(flag)});flag.write_text(phase)
            try:self.create(i==0,f'crash-{i}')
            except (OSError,EOFError):pass
            self.assertEqual(self.process.wait(timeout=12),-9,phase);flag.unlink()
            self.start();self.check(self.create(i==0,f'crash-{i}'));self.stop()
        for when in ('before','after'):
            self.start(fault={'HG_TEST_WRITE_FAILURE':when})
            with self.assertRaises((EOFError,OSError)):self.create(False,'failure-'+when)
            self.assertEqual(self.process.wait(timeout=12),74);self.start()
            recovered=self.check(self.create(False,'failure-'+when));self.assertTrue(recovered['replayed']);self.stop()
        view=observe(self.data/'hive_kv',73);self.assertEqual((view['volumes'],view['inodes'],view['anchors'],view['entries']),(10,10,1,0))
    def test_full_history_replay_and_actual_old_binary_refusal(self):
        self.start(initialize=True);self.stop();empty=self.root/'empty';shutil.copytree(self.data/'hive_kv',empty)
        self.start();first=self.check(self.create(True,'boot'));self.check(self.create(False,'volume'));self.stop()
        self.assertFalse(list((self.data/'hive_guard_raft').glob('snapshot-*')))
        for binary in (OLD,STAGE0):
            result=subprocess.run([binary,f'--config={self.path}'],capture_output=True,timeout=10)
            self.assertNotEqual(result.returncode,0);self.assertIn(b'unsupported command',result.stderr)
        shutil.rmtree(self.data/'hive_kv');shutil.copytree(empty,self.data/'hive_kv')
        self.start();retry=self.check(self.create(True,'boot'));self.assertTrue(retry['replayed']);self.assertEqual(retry['original_index'],first['index'])
        self.checkpoint();self.stop()
        for binary in (OLD,STAGE0):
            result=subprocess.run([binary,f'--config={self.path}'],capture_output=True,timeout=10)
            self.assertNotEqual(result.returncode,0);self.assertIn(b'recovery refused',result.stderr)
        self.start();self.check(self.create(False,'after-checkpoint'));self.stop();self.assertEqual(observe(self.data/'hive_kv',73)['volumes'],3)
    def test_supported_s12b_state_upgrade_without_reinitialization(self):
        with patch.object(single,'BINARY',OLD):self.start(initialize=True);self.put();self.checkpoint();self.stop()
        self.start();self.assertEqual(self.get()['value'],'original');self.check(self.create(True,'upgraded'));self.stop()
        self.assertEqual(observe(self.data/'hive_kv',73)['volumes'],1)

    def test_supported_stage0_upgrade_then_real_bootstrap(self):
        with patch.object(single,'BINARY',STAGE0):self.start(initialize=True);self.put();self.checkpoint();self.stop()
        self.start();self.assertEqual(self.get()['value'],'original');self.check(self.create(True,'stage0-upgraded'));self.stop()
        self.assertEqual(observe(self.data/'hive_kv',73)['volumes'],1)

for name in vars(single.RealRaft):
    if name.startswith('test_'):setattr(SingleVolumes,name,None)

class ClusterVolumes(cluster.Cluster):
    count=4
    def create(self,node,bootstrap,request,**attrs):return self.rpc(node,**payload(bootstrap,request,**attrs))
    def good(self,result):self.assertEqual((result['status'],result.get('outcome')),(0,0),result);return result
    def test_concurrency_failover_and_quorum_isolation(self):
        leader=self.start_all()
        requests=['governance','competing-bootstrap-1','competing-bootstrap-2']
        with ThreadPoolExecutor(max_workers=3) as pool:boots=list(pool.map(lambda request:self.create(leader,True,request),requests))
        self.assertEqual(sum(r['outcome']==0 for r in boots),1)
        self.assertTrue(all(r['status']==0 and r['outcome'] in (0,ALREADY) for r in boots))
        chosen=next(i for i,r in enumerate(boots) if r['outcome']==0);initial=self.good(boots[chosen]);governance_request=requests[chosen]
        self.replicated(max(r['index'] for r in boots))
        follower=next(n for n in self.ports if n!=leader);self.assertEqual(self.create(follower,False,'forbidden')['status'],-11)
        with ThreadPoolExecutor(max_workers=8) as pool:results=list(pool.map(lambda i:self.create(leader,False,f'parallel-{i}'),range(20)))
        for result in results:self.good(result)
        self.assertEqual(sorted(r['volume_id'] for r in results),list(range(2,22)));self.replicated(max(r['index'] for r in results))
        self.stop(leader,crash=True);new=self.leader(exclude=[leader]);retry=self.good(self.create(new,True,governance_request));self.assertTrue(retry['replayed'])
        self.launch(leader);self.replicated(retry['index']);self.network.isolate([new])
        with ThreadPoolExecutor(max_workers=2) as pool:
            minority=pool.submit(self.create,new,False,'partition',mode=0o700)
            majority=self.leader(exclude=[new]);winner=self.good(self.create(majority,False,'partition',mode=0o755))
            self.assertNotEqual(minority.result(timeout=10)['status'],0)
        self.network.isolate([]);self.replicated(winner['index'])
        self.assertTrue(self.create(majority,False,'partition',mode=0o755)['replayed']);self.assertEqual(self.create(majority,False,'partition',mode=0o700)['outcome'],6)
        for node in self.ports:self.stop(node)
        for node in self.ports:
            view=observe(self.root/f'n{node}'/'hive_kv',117);self.assertEqual((view['volumes'],view['anchors'],view['entries'],view['inode_counters']),(22,1,0,0))
    def test_leader_dies_after_commit_before_creation_application(self):
        leader=self.start_all(faults=True);first=self.good(self.create(leader,True,'boot'));self.replicated(first['index'])
        crash=self.root/f'crash-{leader}';crash.write_text('committed_before_apply')
        with self.assertRaises((OSError,EOFError)):self.create(leader,False,'committed-create')
        self.assertEqual(self.processes[leader].wait(timeout=12),-9);crash.unlink()
        replacement=self.leader(exclude=[leader]);retry=self.good(self.create(replacement,False,'committed-create'))
        self.assertTrue(retry['replayed']);self.assertEqual(retry['volume_id'],2)
        self.launch(leader,fault=self.faultable(leader));self.replicated(retry['index'])
        for node in self.ports:self.stop(node)
        for node in self.ports:self.assertEqual(observe(self.root/f'n{node}'/'hive_kv',117)['volumes'],2)
    def test_real_namespace_checkpoint_transfer_and_physical_isolation(self):
        leader=self.start_all();handles={}
        for node in self.ports:
            handles[node]=self.rpc(node,'fragment_allocate')['fragment_id'];payload_=f'local-{node}'.encode()
            with socket.create_connection(('127.0.0.1',self.ports[node][1])) as peer:peer.sendall(struct.pack('!IIQI',node,0,handles[node],len(payload_))+payload_)
            self.wait(lambda:self.fragment_fetch(node,handles[node])==payload_,'local bytes')
        first=self.good(self.create(leader,True,'boot'));self.replicated(first['index']);self.stop(4,crash=True)
        for i in range(140):last=self.good(self.create(leader,False,f'volume-{i}'))
        response=self.rpc(leader,'raft_checkpoint');self.assertEqual(response['status'],0)
        self.wait(lambda:self.rpc(leader,'raft_status')['snapshot_index']>=response['index'],'durable creation checkpoint')
        self.launch(4);self.replicated(last['index']);self.wait(lambda:self.rpc(4,'raft_status')['snapshot_index']>=last['index'],'learner creation checkpoint')
        for node in self.ports:
            self.assertEqual(self.fragment_fetch(node,handles[node]),f'local-{node}'.encode());self.assertEqual(self.rpc(node,'fragment_allocate')['fragment_id'],handles[node]+1)
            self.stop(node)
        for node in self.ports:self.launch(node)
        leader=self.leader();self.replicated(last['index']);self.assertTrue(self.create(leader,True,'boot')['replayed'])
        for node in self.ports:self.stop(node)
        for node in self.ports:self.assertEqual(observe(self.root/f'n{node}'/'hive_kv',117)['volumes'],141)
    def test_s12b_peer_cannot_participate_in_creation_group(self):
        new=cluster.BINARY
        self.launch(1,initialize=True);self.launch(2,initialize=True)
        with patch.object(cluster,'BINARY',OLD):self.launch(3,initialize=True)
        # Fourth learner may join the current voters; old voter remains isolated.
        self.launch(4,initialize=True);leader=self.leader(exclude=[3]);first=self.good(self.create(leader,True,'boot'))
        self.replicated(first['index'],nodes=[1,2,4]);self.wait(lambda:self.rpc(3,'raft_status'),'old diagnostic socket')
        self.assertFalse(self.rpc(3,'raft_status')['ready']);self.assertEqual(self.rpc(3,'raft_status')['metadata_index'],0)
        self.stop(3);self.launch(3);self.replicated(first['index'])

for name in vars(cluster.Cluster):
    if name.startswith('test_'):setattr(ClusterVolumes,name,None)
if __name__=='__main__':unittest.main(verbosity=2)
