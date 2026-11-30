"""Supported typed mutations use real Raft/RocksDB; deferred FS operations reject."""
import json
import signal
import socket
import struct
from concurrent.futures import ThreadPoolExecutor
import unittest
from test_raft_integration import RealRaft, exact
from test_cluster_integration import Cluster


def edit(key,value=None,expect='any',expected=None):
    item=dict(key=key,action='delete' if value is None else 'put',expect=expect)
    if value is not None:item['value']=value
    if expected is not None:item['expected']=expected
    return item


class SingleRouting(RealRaft):
    def batch(self,identity,edits):
        return self.rpc('settings_txn',request_id=identity,edits=edits)

    def test_atomic_settings_and_replay(self):
        self.start(initialize=True)
        changes=[edit('pair.z','Z','absent'),edit('pair.a','A','absent')]
        first=self.batch('create-pair',changes)
        self.assertEqual((first['status'],first['outcome']),(0,0))
        self.assertEqual(self.get('pair.a')['value'],'A');self.assertEqual(self.get('pair.z')['value'],'Z')
        # Sorting canonicalizes the independent edits before encoding/fingerprinting.
        retried=self.batch('create-pair',list(reversed(changes)))
        self.assertTrue(retried['replayed']);self.assertEqual(retried['original_index'],first['index'])
        wrong=self.batch('conflict',[edit('pair.a','new','value','wrong'),edit('pair.z',None,'exists')])
        self.assertEqual(wrong['outcome'],3)
        self.assertEqual(self.get('pair.a')['value'],'A');self.assertEqual(self.get('pair.z')['value'],'Z')
        mixed=[edit('pair.z',None,'value','Z'),edit('pair.a','new','value','A')]
        applied=self.batch('mixed',mixed);self.assertEqual(applied['outcome'],0)
        self.assertEqual(self.get('pair.a')['value'],'new');self.assertEqual(self.get('pair.z')['status'],-2)
        # An earlier failed business precondition remains the original result.
        self.assertEqual(self.batch('conflict',[edit('pair.a','new','value','wrong'),edit('pair.z',None,'exists')])['outcome'],3)
        reused=self.batch('create-pair',[edit('different','bad')]);self.assertEqual(reused['outcome'],6)
        self.stop(crash=True);self.start()
        replay=self.batch('mixed',mixed);self.assertTrue(replay['replayed'])
        self.assertEqual(replay['original_index'],applied['index'])
        self.assertEqual(self.get('pair.a')['value'],'new');self.assertEqual(self.get('pair.z')['status'],-2)
        # Opcode 53 and 54 share request identity, preventing cross-command reuse.
        self.assertEqual(self.put(request='mixed',key='pair.a',value='bad')['outcome'],6)
        self.stop()

    def test_malformed_and_unsupported_reject_without_mutation(self):
        self.start(initialize=True)
        before=self.rpc('metadata_digest')
        invalid=[[],[edit('same','1'),edit('same','2')],[edit('x','y')]*5,
                 [dict(key='x',action='put',value='y',expect='value')],
                 [dict(key='x',action='delete',value='y',expect='any')],
                 [dict(key='x',action='put',value='y',expect='any',raw_key='iw')],
                 [edit('bad/key','y')],[edit('x','y','unknown')]]
        for changes in invalid:self.assertEqual(self.batch('malformed',changes)['status'],-22)
        # Complete namespace/rename/publication/security/projection operations are
        # intentionally unsupported, not simulated successes using fake records.
        for op in ('create','mkdir','symlink','hard_link','unlink','rmdir','rename','move',
                   'volume_inode_put','volume_dentry_put','volume_super_set','root_dentry_put',
                   'volume_block_put','volume_block_put_contig','manifest_publish','cas_reference',
                   'lease_make','lease_renew','lease_release','session_put','token_create',
                   'token_revoke','update_setting','sql_projection_reconcile','snapshot','retention',
                   'rebalance','raw_transaction','put_inode','put_block','join_node'):
            self.assertEqual(self.rpc(op,volume_id=1,inode=7,source='a',destination='b')['status'],-95,op)
        self.assertEqual(self.rpc('metadata_digest'),before)
        self.stop()

    def test_physical_bytes_retained_after_metadata_failure(self):
        self.start(initialize=True)
        payload=b'candidate orphan retained after rejected publication'*60
        with socket.create_connection(('127.0.0.1',self.ports[1])) as peer:
            peer.sendall(struct.pack('!IIQI',1,0,42,len(payload))+payload)
        def fetch():
            with socket.create_connection(('127.0.0.1',self.ports[1])) as peer:
                peer.sendall(struct.pack('!IIQI',1,0,42,0))
                _,_,_,n=struct.unpack('!IIQI',exact(peer,20));return exact(peer,n)
        import time
        for _ in range(50):
            if fetch()==payload:break
            time.sleep(.02)
        self.assertEqual(fetch(),payload)
        self.assertEqual(self.rpc('volume_block_put',fragment_id=42)['status'],-95)
        self.assertEqual(fetch(),payload)
        self.stop();self.start(fault={'HG_TEST_WRITE_FAILURE':'before'})
        changes=[edit('publish.a','A'),edit('publish.b','B')]
        with self.assertRaises((OSError,EOFError)):self.batch('failure',changes)
        self.assertEqual(self.process.wait(timeout=10),74)
        self.start()
        # Committed settings recover atomically; they are not content references.
        self.assertEqual(self.get('publish.a')['value'],'A');self.assertEqual(self.get('publish.b')['value'],'B')
        self.assertTrue(self.batch('failure',changes)['replayed'])
        self.assertEqual(fetch(),payload)
        self.assertEqual(self.rpc('manifest_publish',fragment_id=42)['status'],-95)
        self.assertEqual(fetch(),payload)
        self.stop()


class ClusterRouting(Cluster):
    def put(self,node,request='request-1',key='shared.key',value='original',success=True):
        result=self.rpc(node,'settings_txn',request_id=request,edits=[edit(key,value),edit(key+'.peer',value)])
        if success:self.assertEqual((result['status'],result.get('outcome')),(0,0),result)
        return result

    def test_batch_follower_failure(self):self.storage_failure(False)
    def test_batch_leader_failure(self):self.storage_failure(True)
    def test_batch_committed_unapplied_recovery(self):super().test_committed_unapplied_recovery()
    def test_batch_restart_and_leader_replay(self):super().test_failover_catchup_and_idempotency()
    def test_batch_quorum_loss(self):super().test_partition_quorum_and_conflicting_requests()

    def test_old_peer_protocol_rejected(self):
        import hashlib
        leader=self.start_all();self.put(leader)
        target=next(n for n in self.ports if n!=leader);source=leader
        before=self.rpc(target,'metadata_digest')
        address=f'127.0.0.1:{self.ports[source][2]}'.encode()+b'\0'
        address+=b'\0'*(-len(address)%8)
        native=struct.pack('<QQQ',self.network.native_protocol,source,len(address))+address
        old=b'HGRP\0\1\0\0'+hashlib.sha256((self.root/'cluster.manifest').read_bytes()).digest()
        with socket.create_connection(('127.0.0.2',self.ports[target][2]),timeout=3) as peer:
            peer.sendall(native+old)
            self.assertEqual(exact(peer,40)[:8],b'HGRP\0\12\0\0')
            try:self.assertEqual(peer.recv(1),b'')
            except ConnectionResetError:pass
        self.assertEqual(self.rpc(target,'metadata_digest'),before)
        healthy=self.put(leader,'after-rejected-v1','protocol.key','healthy')
        self.replicated(healthy['index'])

    def test_concurrent_conditional_edits(self):
        leader=self.start_all();self.put(leader,value='base')
        def competing(i):
            return self.rpc(leader,'settings_txn',request_id=f'cas-{i}',edits=[
                edit('shared.key',str(i),'value','base'),edit('shared.key.peer',str(i),'value','base')])
        with ThreadPoolExecutor(max_workers=8) as pool:results=list(pool.map(competing,range(12)))
        self.assertTrue(all(r['status']==0 for r in results))
        won=[r for r in results if r['outcome']==0]
        self.assertEqual(len(won),1)
        self.assertTrue(all(r['outcome'] in (0,3) for r in results))
        self.replicated(max(r['index'] for r in results))
        a=self.rpc(leader,'setting_get',key='shared.key')['value']
        self.assertEqual(self.rpc(leader,'setting_get',key='shared.key.peer')['value'],a)
        for node in self.ports:
            self.assertEqual(self.rpc(node,'setting_get_local',key='shared.key')['value'],a)

# Fixtures/helpers are reused; their accepted regression suites run separately.
for name in vars(RealRaft):
    if name.startswith('test_'):setattr(SingleRouting,name,None)
for name in vars(Cluster):
    if name.startswith('test_'):setattr(ClusterRouting,name,None)

del RealRaft,Cluster

if __name__=='__main__':unittest.main(verbosity=2)
