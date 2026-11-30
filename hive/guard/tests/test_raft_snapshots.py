"""Portable metadata checkpoints, real libraft/RocksDB and independent processes."""
import os
import signal
import socket
import struct
import time
import unittest
from test_raft_integration import RealRaft,exact
from test_cluster_integration import Cluster

class SingleSnapshots(RealRaft):
    def checkpoint(self):
        result=self.rpc('raft_checkpoint');self.assertEqual(result['status'],0,result)
        until=time.monotonic()+10
        while time.monotonic()<until:
            state=self.rpc('raft_status')
            if state['snapshot_index']>=result['index']:return state
            time.sleep(.03)
        self.fail('no durable Raft snapshot')

    def test_snapshot_restart_replay(self):
        self.start(initialize=True)
        first=self.put()
        for i in range(24):self.put(request=f'entry-{i}',key=f'key.{i}',value=str(i))
        checkpoint=self.checkpoint()
        self.assertGreaterEqual(checkpoint['snapshot_index'],first['index'])
        self.stop();self.start()
        self.assertEqual(self.get()['value'],'original')
        self.assertTrue(self.put()['replayed'])
        self.assertEqual(self.put(value='conflicting')['outcome'],6)
        self.put('tail','tail.key','tail')
        self.stop(crash=True);self.start()
        self.assertEqual(self.get('tail.key')['value'],'tail')
        self.assertTrue(self.put('tail','tail.key','tail')['replayed'])
        self.stop()

    def test_checkpoint_without_metadata_commands(self):
        self.start(initialize=True);checkpoint=self.checkpoint()
        self.assertEqual(checkpoint['metadata_index'],0)
        self.stop();self.start();self.assertEqual(self.rpc('metadata_digest')['metadata_index'],0)
        self.put();self.stop()

    def test_interrupted_capture_persist_and_compaction(self):
        crash=self.root/'crash-phase'
        self.start(initialize=True,fault={'HG_TEST_CRASH_PHASE_FILE':str(crash)})
        self.put()
        for phase in ('snapshot_before_capture','snapshot_captured','snapshot_before_persist',
                      'snapshot_durable_before_memory_compaction','snapshot_compacted',
                      'native_snapshot_partial_write','native_compaction_before_unlink','native_compaction_after_unlink'):
            # At least one metadata update beyond the previous checkpoint.
            for i in range(24):self.put(f'before-{phase}-{i}','crash.key',phase)
            crash.write_text(phase)
            try:self.rpc('raft_checkpoint')
            except (EOFError,OSError):pass
            self.assertEqual(self.process.wait(timeout=12),-9,phase)
            crash.unlink();self.start(fault={'HG_TEST_CRASH_PHASE_FILE':str(crash)})
            self.assertEqual(self.get('crash.key')['value'],phase)
            self.assertTrue(self.put()['replayed'])
        self.stop()

    def test_missing_required_snapshot_refused(self):
        self.start(initialize=True)
        for batch in range(2):
            for i in range(32):self.put(f'segment-{batch}-{i}','segment.key',str(i))
            self.checkpoint()
        self.stop()
        files=list((self.data/'hive_guard_raft').glob('snapshot-*'));self.assertTrue(files)
        for path in files:path.unlink()
        import subprocess
        from test_raft_integration import BINARY
        result=subprocess.run([BINARY,f'--config={self.path}'],capture_output=True,timeout=10)
        self.assertNotEqual(result.returncode,0)

    def test_corrupt_checkpoint_refused(self):
        self.start(initialize=True);self.put();self.checkpoint();before_digest=self.rpc('metadata_digest');self.stop()
        files=[p for p in (self.data/'hive_guard_raft').glob('snapshot-*') if p.suffix!='.meta']
        self.assertTrue(files)
        latest=max(files,key=lambda p:int(p.name.split('-')[2]))
        original=latest.read_bytes();data=bytearray(original);data[len(data)//2]^=0x80;latest.write_bytes(data)
        import subprocess
        from test_raft_integration import BINARY
        result=subprocess.run([BINARY,f'--config={self.path}'],capture_output=True,timeout=10)
        self.assertNotEqual(result.returncode,0)
        latest.write_bytes(original);self.start()
        self.assertEqual(self.rpc('metadata_digest'),before_digest);self.stop()

# Inherited tests are run separately, not accidentally duplicated here.
for name in vars(RealRaft):
    if name.startswith('test_'):setattr(SingleSnapshots,name,None)
class ClusterSnapshots(Cluster):
    count=4
    def checkpoint(self,node):
        result=self.rpc(node,'raft_checkpoint');self.assertEqual(result['status'],0,result)
        return self.wait(lambda:self.rpc(node,'raft_status') if self.rpc(node,'raft_status')['snapshot_index']>=result['index'] else None,'durable checkpoint')

    def test_lagging_learner_physical_install_and_failover(self):
        leader=self.start_all()
        handles={}
        for node in self.ports:
            allocation=self.rpc(node,'fragment_allocate');self.assertEqual(allocation['status'],0)
            handles[node]=allocation['fragment_id']
            payload=('local-node-'+str(node)).encode()*80
            with socket.create_connection(('127.0.0.1',self.ports[node][1])) as peer:
                peer.sendall(struct.pack('!IIQI',node,0,handles[node],len(payload))+payload)
            self.wait(lambda:self.fragment_fetch(node,handles[node])==payload,'initial local bytes')
        first=self.put(leader)
        self.replicated(first['index'])
        self.network.isolate([4]);self.stop(4,crash=True)
        for i in range(140):last=self.put(leader,f'compacted-{i}',f'key.{i}',str(i))
        self.checkpoint(leader)
        self.wait(lambda:all(self.rpc(n,'raft_status')['snapshot_index']>=128 for n in (1,2,3)),'leader and follower checkpoints')
        self.network.isolate([]);self.launch(4)
        self.replicated(last['index'])
        self.wait(lambda:self.rpc(4,'raft_status')['snapshot_index']>=last['index'],'learner snapshot install')
        for node in self.ports:
            with socket.create_connection(('127.0.0.1',self.ports[node][1])) as peer:
                peer.sendall(struct.pack('!IIQI',node,0,handles[node],0))
                size=struct.unpack('!IIQI',exact(peer,20))[3]
                self.assertEqual(exact(peer,size),('local-node-'+str(node)).encode()*80)
            allocation=self.rpc(node,'fragment_allocate')
            self.assertEqual(allocation['fragment_id'],handles[node]+1)
        self.stop(leader,crash=True)
        new=self.leader(exclude=[leader]);retry=self.put(new)
        self.assertTrue(retry['replayed']);self.assertEqual(retry['original_index'],first['index'])
        self.assertEqual(self.put(new,value='conflict',success=False)['outcome'],6)
        self.launch(leader)
        last=self.put(new,'after-snapshot-election','new.key','new')
        self.replicated(last['index'])
        for node in self.ports:self.stop(node)
        for node in self.ports:self.launch(node)
        self.leader();self.replicated(last['index'])

    def test_lagging_voter_snapshot_install(self):
        leader=self.start_all();first=self.put(leader);self.replicated(first['index'])
        victim=next(n for n in (1,2,3) if n!=leader)
        self.network.isolate([victim]);self.stop(victim,crash=True)
        for i in range(140):last=self.put(leader,f'voter-{i}',f'voter.{i}',str(i))
        self.checkpoint(leader)
        live=[n for n in self.ports if n!=victim]
        self.wait(lambda:all(self.rpc(n,'raft_status')['snapshot_index']>=128 for n in live),'surviving checkpoints')
        self.network.isolate([]);self.launch(victim)
        self.replicated(last['index'])
        self.wait(lambda:self.rpc(victim,'raft_status')['snapshot_index']>=last['index'],'voter snapshot install')
        status=self.rpc(victim,'raft_status');self.assertEqual((status['voters'],status['quorum']),(3,2))
        self.assertTrue(self.put(leader)['replayed'])
        last=self.put(leader,'after-voter-restore','voter.restored','yes');self.replicated(last['index'])

    def test_previous_peer_versions_refused(self):
        import hashlib
        leader=self.start_all();self.put(leader)
        target=next(n for n in self.ports if n!=leader)
        address=f'127.0.0.1:{self.ports[leader][2]}'.encode()+b'\0';address+=b'\0'*(-len(address)%8)
        native=struct.pack('<QQQ',self.network.native_protocol,leader,len(address))+address
        digest=hashlib.sha256((self.root/'cluster.manifest').read_bytes()).digest()
        for version in (1,2,3,4,5,6,7,8,9):
            with socket.create_connection(('127.0.0.2',self.ports[target][2]),timeout=3) as peer:
                peer.sendall(native+b'HGRP'+struct.pack('!HH',version,0)+digest)
                self.assertEqual(exact(peer,40)[:8],b'HGRP\0\12\0\0')
                try:self.assertEqual(peer.recv(1),b'')
                except ConnectionResetError:pass
        self.assertEqual(self.rpc(leader,'snapshot')['status'],-95)

    def test_transfer_cuts_interrupted_install_and_write_errors(self):
        leader=self.start_all(faults=True)
        expected={}
        for node in self.ports:
            expected[node]=('preserve-node-'+str(node)).encode()*80
            self.assertEqual(self.rpc(node,'fragment_allocate')['fragment_id'],(node<<32)|1)
            with socket.create_connection(('127.0.0.1',self.ports[node][1])) as peer:
                peer.sendall(struct.pack('!IIQI',node,0,42,len(expected[node]))+expected[node])
            self.wait(lambda:self.fragment_fetch(node,42)==expected[node],'initial physical bytes')
        first=self.put(leader)
        counter=1
        for case in ('transfer-cut','snapshot_before_install','snapshot_installed','write-before','write-after'):
            self.network.isolate([4]);self.stop(4,crash=True)
            for i in range(140):last=self.put(leader,f'{case}-{i}',f'case.{i}',case)
            self.checkpoint(leader)
            if case=='transfer-cut':self.network.cut_snapshot_once.add(4)
            elif case.startswith('write-'):(self.root/'failure-4').write_text(case[6:])
            else:(self.root/'crash-4').write_text(case)
            self.network.isolate([]);self.launch(4,fault=self.faultable(4))
            if case=='transfer-cut':
                self.wait(lambda:4 in self.network.cut_observed,'partial real snapshot transfer cut')
            else:
                self.wait(lambda:self.processes[4].poll() is not None,'installation fail-stop')
                self.assertEqual(self.processes[4].returncode,74 if case.startswith('write-') else -9)
                for flag in ('failure-4','crash-4'):(self.root/flag).unlink(missing_ok=True)
                self.launch(4,fault=self.faultable(4))
            self.replicated(last['index'])
            self.wait(lambda:self.rpc(4,'raft_status')['snapshot_index']>=last['index'],'recovered snapshot position')
            for node in self.ports:self.assertEqual(self.fragment_fetch(node,42),expected[node])
            counter+=1
            self.assertEqual(self.rpc(4,'fragment_allocate')['fragment_id'],(4<<32)|counter)
            self.assertTrue(self.put(leader)['replayed'])
            self.assertEqual(self.put(leader,value='reused',success=False)['outcome'],6)

for name in vars(Cluster):
    if name.startswith('test_'):setattr(ClusterSnapshots,name,None)
del RealRaft,Cluster
if __name__=='__main__':unittest.main(verbosity=2)
