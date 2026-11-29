"""Native libraft recovery with fixture namespaces; no filesystem writer RPC."""
import os
from pathlib import Path
import shutil
import subprocess
import time
import unittest
import test_raft_integration as single
import test_cluster_integration as cluster

OLD=os.environ['HG_STAGE0_BINARY']
FIXTURE=os.environ['HG_FS_RECOVERY_FIXTURE']
NEW=single.BINARY

class FilesystemRecovery(single.RealRaft):
    def checkpoint(self):
        response=self.rpc('raft_checkpoint');self.assertEqual(response['status'],0,response)
        end=time.monotonic()+12
        while time.monotonic()<end:
            status=self.rpc('raft_status')
            if status['snapshot_index']>=response['index']:return status
            time.sleep(.03)
        self.fail('native checkpoint did not persist')

    def edit(self,operation):
        result=subprocess.run([FIXTURE,operation,str(self.data/'hive_kv')],capture_output=True,timeout=10)
        self.assertEqual(result.returncode,0,result.stderr)

    def test_actual_stage0_checkpoint_and_retained_history_upgrade(self):
        try:
            single.BINARY=OLD
            self.start(initialize=True);first=self.put();self.checkpoint()
            self.put('old-tail','old.tail','retained');self.stop()
        finally:single.BINARY=NEW
        snapshots=list((self.data/'hive_guard_raft').glob('snapshot-*'))
        self.assertTrue(any(b'HGRS\0\1\0\0' in p.read_bytes() for p in snapshots))
        self.start();self.assertEqual(self.get()['value'],'original');self.assertEqual(self.get('old.tail')['value'],'retained')
        retry=self.put();self.assertTrue(retry['replayed']);self.assertEqual(retry['original_index'],first['index'])
        self.put('new-tail','new.tail','new');self.checkpoint();self.stop()
        self.assertTrue(any(b'HGRS\0\5\0\0' in p.read_bytes() for p in (self.data/'hive_guard_raft').glob('snapshot-*')))
        old=subprocess.run([OLD,f'--config={self.path}'],capture_output=True,timeout=10)
        self.assertNotEqual(old.returncode,0);self.assertIn(b'recovery refused',old.stderr)
        self.start();self.assertEqual(self.get('new.tail')['value'],'new');self.stop()

    def test_native_graph_checkpoint_equal_ahead_and_behind_recovery(self):
        self.start(initialize=True);self.stop()
        empty=self.root/'empty-compatible-kv';shutil.copytree(self.data/'hive_kv',empty)
        self.start();first=self.put();self.stop();self.edit('seed')
        self.start();graph_digest=self.rpc('metadata_digest');checkpoint=self.checkpoint();self.stop()
        self.start();self.assertEqual(self.rpc('metadata_digest'),graph_digest)
        for op in ('create_volume','create_file','create_directory','lookup','rename','hard_link','unlink','junction','reserve_ids','allocation_fixture'):
            self.assertEqual(self.rpc(op)['status'],-95,op)
        self.put('after-graph','after.graph','ahead');self.stop(crash=True)
        self.start();self.assertEqual(self.get('after.graph')['value'],'ahead');self.assertTrue(self.put()['replayed']);self.checkpoint();self.stop()
        # Restore an explicitly captured earlier complete DB in this private
        # fixture. Native durable Raft checkpoint must atomically recover it.
        shutil.rmtree(self.data/'hive_kv');shutil.copytree(empty,self.data/'hive_kv')
        self.start();self.assertEqual(self.get()['value'],'original');self.assertEqual(self.get('after.graph')['value'],'ahead')
        self.assertGreaterEqual(self.rpc('raft_status')['metadata_index'],first['index'])
        self.assertTrue(self.put()['replayed']);self.stop()
        self.edit('corrupt')
        refused=subprocess.run([NEW,f'--config={self.path}'],capture_output=True,timeout=10)
        self.assertNotEqual(refused.returncode,0);self.assertIn(b'graph validation refused',refused.stderr)

    def test_corrupt_full_history_state_refused_before_readiness(self):
        self.start(initialize=True);self.put();self.stop();self.edit('seed');self.edit('corrupt')
        result=subprocess.run([NEW,f'--config={self.path}'],capture_output=True,timeout=10)
        self.assertNotEqual(result.returncode,0);self.assertIn(b'graph validation refused',result.stderr)

for name in vars(single.RealRaft):
    if name.startswith('test_'):setattr(FilesystemRecovery,name,None)

class MixedPeers(cluster.Cluster):
    def test_real_old_binary_cannot_participate_then_coordinated_restart(self):
        self.launch(1,initialize=True);self.launch(2,initialize=True)
        try:
            cluster.BINARY=OLD;self.launch(3,initialize=True)
        finally:cluster.BINARY=NEW
        leader=self.leader(exclude=[3]);first=self.put(leader)
        self.replicated(first['index'],nodes=[1,2])
        self.wait(lambda:self.rpc(3,'raft_status'),'old node diagnostic socket')
        time.sleep(.8)
        old=self.rpc(3,'raft_status');self.assertFalse(old['ready']);self.assertFalse(old['leader'])
        self.assertEqual(old['metadata_index'],0)
        self.assertNotEqual(self.put(3,request='blocked',value='old',success=False)['status'],0)
        for node in self.ports:self.stop(node)
        for node in self.ports:self.launch(node)
        leader=self.leader();self.replicated(first['index'])
        self.assertTrue(self.put(leader)['replayed'])
        last=self.put(leader,request='coordinated',key='upgrade.ok',value='yes');self.replicated(last['index'])

for name in vars(cluster.Cluster):
    if name.startswith('test_'):setattr(MixedPeers,name,None)
class FilesystemSnapshotCluster(cluster.Cluster):
    count=4
    def test_actual_graph_snapshot_transfer_to_lagging_learner(self):
        import socket
        import struct
        leader=self.start_all();first=self.put(leader);self.replicated(first['index'])
        local=self.rpc(4,'fragment_allocate')['fragment_id'];payload=b'preserved-local-learner'
        with socket.create_connection(('127.0.0.1',self.ports[4][1])) as peer:
            peer.sendall(struct.pack('!IIQI',4,0,local,len(payload))+payload)
        self.wait(lambda:self.fragment_fetch(4,local)==payload,'physical learner bytes')
        for node in self.ports:self.stop(node)
        for node in (1,2,3):
            result=subprocess.run([FIXTURE,'seed',str(self.root/f'n{node}'/'hive_kv'),'117'],capture_output=True,timeout=10)
            self.assertEqual(result.returncode,0,result.stderr);self.launch(node)
        leader=self.leader()
        for i in range(140):last=self.put(leader,request=f'graph-transfer-{i}',key=f'graph.key.{i}',value=str(i))
        response=self.rpc(leader,'raft_checkpoint');self.assertEqual(response['status'],0,response)
        self.wait(lambda:self.rpc(leader,'raft_status')['snapshot_index']>=response['index'],'durable HGFS checkpoint')
        self.launch(4);self.replicated(last['index'])
        self.wait(lambda:self.rpc(4,'raft_status')['snapshot_index']>=last['index'],'actual graph checkpoint installed by learner')
        self.assertEqual(self.fragment_fetch(4,local),payload)
        self.assertEqual(self.rpc(4,'fragment_allocate')['fragment_id'],local+1)
        self.stop(4,crash=True);self.launch(4);self.replicated(last['index'])
        self.assertEqual(self.fragment_fetch(4,local),payload)
        self.assertTrue(self.put(leader)['replayed'])

for name in vars(cluster.Cluster):
    if name.startswith('test_'):setattr(FilesystemSnapshotCluster,name,None)
if __name__=='__main__':unittest.main(verbosity=2)
