"""Additional cross-stage boundaries, reusing actual guard-process fixtures."""
import copy
import json
import re
import socket
import subprocess
import time
import unittest
from test_raft_integration import RealRaft,BINARY
from test_config_cli import ConfigurationCLI

class ProductionSafeguards(ConfigurationCLI):
    def test_four_storage_three_voters_and_one_learner(self):
        self.config.update(self.members(4),mode='production')
        self.config['raft_members'][3]['role']='learner'
        text=self.good();self.assertIn('configured_voters=3 required_quorum=2',text)
        self.assertFalse((self.root/'node1').exists())
        self.bad('at least one voter',config=self.config|{'raft_members':[m|{'role':'learner'} for m in self.config['raft_members']]})
    def test_separate_storage_and_raft_lists(self):
        self.config.update(self.members(4),mode='production')
        self.config['raft_members']=self.config['raft_members'][:3]
        text=self.good();self.assertIn('configured_voters=3 required_quorum=2',text)
        self.config['raft_members'].append(dict(id=5,address='127.0.0.1:17777',role='voter'))
        self.bad('absent from storage membership')
    def test_production_refuses_before_touching_populated_paths(self):
        self.config.update(self.members(4),mode='production')
        self.config['raft_members'][3]['role']='learner'
        data=self.root/'node1';data.mkdir();sentinel=data/'keep';sentinel.write_bytes(b'existing metadata untouched')
        for initialize in (False,True):
            result=self.run_guard(*(['--initialize'] if initialize else []),check=False)
            self.assertNotEqual(result.returncode,0);self.assertIn('production startup is disabled',result.stderr)
            self.assertEqual(set(data.iterdir()),{sentinel});self.assertEqual(sentinel.read_bytes(),b'existing metadata untouched')

class RuntimeSafeguards(RealRaft):
    def second(self,alias=False):
        holders=[socket.socket() for _ in range(3)]
        for s in holders:s.bind(('127.0.0.1',0))
        ports=[s.getsockname()[1] for s in holders]
        for s in holders:s.close()
        cfg=copy.deepcopy(self.config);cfg['storage_node_id']=2;cfg['cluster_id']=74
        cfg['data_dir']=str(self.root/'node2');cfg['storage_nodes'][0].update(id=2,guard_port=ports[0],stripe_port=ports[1])
        cfg['raft_members'][0].update(id=2,address=f'127.0.0.1:{ports[2]}')
        target=self.sock
        if alias:
            link=self.root/'alias';link.symlink_to(self.data,target_is_directory=True);target=link/self.sock.name
        cfg['guard_socket']=str(target);path=self.root/'node2.json';path.write_text(json.dumps(cfg))
        log=open(self.root/'second.log','w+');self.logs.append(log)
        p=subprocess.Popen([BINARY,f'--config={path}','--initialize'],stdout=log,stderr=log)
        self.addCleanup(lambda:(p.kill(),p.wait()) if p.poll() is None else None)
        return p,log
    def collision(self,alias=False):
        self.start(initialize=True);self.put('first','socket.owner','first guard')
        inode=self.sock.stat().st_ino
        other,log=self.second(alias)
        until=time.monotonic()+4
        while other.poll() is None and time.monotonic()<until:time.sleep(.03)
        self.assertIsNotNone(other.poll(),'second guard replaced a live control socket')
        self.assertNotEqual(other.returncode,0)
        log.flush();log.seek(0);self.assertIn("control socket",log.read())
        self.assertEqual(self.sock.stat().st_ino,inode)
        self.assertEqual(self.get('socket.owner')['value'],'first guard');self.stop()
    def test_live_control_socket_cannot_be_replaced(self):self.collision()
    def test_socket_parent_alias_cannot_evade_ownership(self):self.collision(True)
    def test_simultaneous_control_socket_claim_has_one_winner(self):
        self.data.mkdir();self.path.write_text(json.dumps(self.config))
        log=open(self.root/'first.log','w+');self.logs.append(log)
        first=subprocess.Popen([BINARY,f'--config={self.path}','--initialize'],stdout=log,stderr=log)
        self.process=first;other,_=self.second()
        until=time.monotonic()+8
        while first.poll() is None and other.poll() is None and time.monotonic()<until:time.sleep(.03)
        live=[p for p in (first,other) if p.poll() is None]
        self.assertEqual(len(live),1,'concurrent guards must not both own one control endpoint')
        loser=other if live[0] is first else first;self.assertNotEqual(loser.returncode,0)
        self.process=live[0]
        until=time.monotonic()+8
        while time.monotonic()<until:
            try:
                state=self.rpc('raft_status')
                if state['ready'] and state['leader']:break
            except (OSError,EOFError):pass
            time.sleep(.02)
        else:self.fail('winning guard did not expose its ready control socket')
        self.assertEqual(self.put('winner','socket.owner','one winner')['outcome'],0);self.stop()
    def test_existing_live_listener_without_owner_file_is_preserved(self):
        self.data.mkdir();listener=socket.socket(socket.AF_UNIX);listener.bind(str(self.sock));listener.listen(2)
        self.addCleanup(listener.close);inode=self.sock.stat().st_ino
        other,log=self.second();self.assertNotEqual(other.wait(timeout=10),0)
        log.flush();log.seek(0);self.assertIn('live/invalid endpoint',log.read())
        self.assertEqual(self.sock.stat().st_ino,inode)
    def test_nonempty_owner_sidecar_is_not_overwritten(self):
        self.data.mkdir();sidecar=self.data/(self.sock.name+'.owner.lock');sidecar.write_bytes(b'preserve unrelated bytes');sidecar.chmod(0o600)
        other,log=self.second();self.assertNotEqual(other.wait(timeout=10),0)
        self.assertEqual(sidecar.read_bytes(),b'preserve unrelated bytes')
    def test_success_response_follows_committed_durable_apply(self):
        self.start(initialize=True);result=self.put('trace','durable.trace','value');index=result['index']
        log=self.logs[-1];log.flush();log.seek(0);text=log.read()
        events=[]
        for match in re.finditer(r'phase=(\w+) index=(\d+) stored=(\d+) committed=(\d+) applied=(\d+)',text):
            if int(match[2])==index:events.append((match[1],*(int(match[i]) for i in range(3,6))))
        phases=[event[0] for event in events]
        self.assertLess(phases.index('committed_before_apply'),phases.index('rocksdb_applied'))
        self.assertLess(phases.index('rocksdb_applied'),phases.index('before_response'))
        success=events[phases.index('before_response')];self.assertTrue(all(n>=index for n in success[1:]))
        before=self.rpc('metadata_digest');self.assertEqual(self.rpc('fragment_allocate')['status'],0)
        self.assertEqual(self.rpc('metadata_digest'),before);self.stop()
    def test_disabled_stage1_interfaces_reject_without_mutation(self):
        self.start(initialize=True);before=self.rpc('metadata_digest')
        for op in ('volume_create','root_create','create','mkdir','inode_update','dentry_update','rename','unlink','delete',
                   'manifest_publish','cas_reference','sql_projection_reconcile','lease_make','session_put','token_create',
                   'membership_change','adopt_node','filesystem_snapshot','version_reclaim','physical_gc','allocation_fixture'):
            self.assertEqual(self.rpc(op)['status'],-95,op)
        self.assertEqual(self.rpc('metadata_digest'),before);self.stop()

for name in vars(ConfigurationCLI):
    if name.startswith('test_'):setattr(ProductionSafeguards,name,None)
for name in vars(RealRaft):
    if name.startswith('test_'):setattr(RuntimeSafeguards,name,None)
del ConfigurationCLI,RealRaft
if __name__=='__main__':unittest.main(verbosity=2)
