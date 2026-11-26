"""Independent real libraft/RocksDB processes. Proxies only cut real TCP links."""
import asyncio
from concurrent.futures import ThreadPoolExecutor
import hashlib
import json
import os
from pathlib import Path
import signal
import socket
import struct
import subprocess
import tempfile
import threading
import time
import unittest
from test_raft_integration import exact, BINARY, FAULT_BINARY


class RaftNetwork:
    def __init__(self, ports):
        self.ports=ports
        self.loop=asyncio.new_event_loop()
        self.connections={}
        self.cut_snapshot_once=set();self.cut_observed=set()
        self.isolated=set()
        self.servers=[]
        self.thread=threading.Thread(target=self.loop.run_forever,daemon=True)
        self.thread.start()
        asyncio.run_coroutine_threadsafe(self.start(),self.loop).result(5)

    async def start(self):
        for node,port in self.ports.items():
            self.servers.append(await asyncio.start_server(
                lambda reader,writer,target=node:self.connection(reader,writer,target),'127.0.0.1',port))

    async def connection(self, reader, writer, target):
        remote=None
        tasks=[]
        try:
            preamble=await asyncio.wait_for(reader.readexactly(24),5)
            self.native_protocol=struct.unpack('<QQQ',preamble)[0]
            # libraft 0.22.1's native TCP handshake: three little-endian u64s.
            _,source,_=struct.unpack('<QQQ',preamble)
            if source in self.isolated or target in self.isolated:
                return
            upstream,remote=await asyncio.open_connection('127.0.0.2',self.ports[target])
            self.connections[writer]=(source,target,remote)
            remote.write(preamble)
            await remote.drain()
            async def copy(src,dst):
                tail=b''
                while True:
                    data=await src.read(65536)
                    if not data or source in self.isolated or target in self.isolated:
                        return
                    if target in self.cut_snapshot_once and b'HGRS' in tail+data:
                        self.cut_snapshot_once.remove(target);self.cut_observed.add(target)
                        dst.write(data[:max(1,len(data)//2)]);await dst.drain();return
                    tail=(tail+data)[-3:]
                    dst.write(data)
                    await dst.drain()
            tasks=[asyncio.create_task(copy(reader,remote)),asyncio.create_task(copy(upstream,writer))]
            await asyncio.wait(tasks,return_when=asyncio.FIRST_COMPLETED)
        except (OSError,asyncio.IncompleteReadError,asyncio.TimeoutError):
            pass
        finally:
            for task in tasks:
                task.cancel()
            if tasks:
                await asyncio.gather(*tasks,return_exceptions=True)
            self.connections.pop(writer,None)
            writer.close()
            if remote:
                remote.close()
            try:
                await writer.wait_closed()
                if remote:
                    await remote.wait_closed()
            except OSError:
                pass

    def isolate(self, nodes):
        async def change():
            self.isolated=set(nodes)
            for writer,(source,target,remote) in list(self.connections.items()):
                if source in self.isolated or target in self.isolated:
                    writer.close();remote.close()
        asyncio.run_coroutine_threadsafe(change(),self.loop).result(5)

    def close(self):
        async def finish():
            for server in self.servers:
                server.close()
                await server.wait_closed()
            for writer,(_,_,remote) in list(self.connections.items()):
                writer.close();remote.close()
            tasks=[t for t in asyncio.all_tasks() if t is not asyncio.current_task()]
            for task in tasks:
                task.cancel()
            await asyncio.gather(*tasks,return_exceptions=True)
        asyncio.run_coroutine_threadsafe(finish(),self.loop).result(5)
        self.loop.call_soon_threadsafe(self.loop.stop)
        self.thread.join(timeout=5)
        self.loop.close()


class Cluster(unittest.TestCase):
    count=3
    def setUp(self):
        self.tmp=tempfile.TemporaryDirectory(prefix='hg-cluster-',dir='/tmp')
        self.root=Path(self.tmp.name)
        self.processes={};self.logs=[];self.paths={};self.configs={}
        self.addCleanup(self.tmp.cleanup)
        self.addCleanup(self.cleanup)
        holders=[socket.socket() for _ in range(self.count*3)]
        for s in holders:s.bind(('127.0.0.1',0))
        ports=[s.getsockname()[1] for s in holders]
        for s in holders:s.close()
        self.ports={i+1:ports[3*i:3*i+3] for i in range(self.count)}
        self.network=RaftNetwork({node:p[2] for node,p in self.ports.items()})
        storage=[dict(id=i,address='127.0.0.1',guard_port=p[0],stripe_port=p[1],capacity_bytes=1<<40)
                 for i,p in self.ports.items()]
        members=[dict(id=i,address=f'127.0.0.1:{p[2]}',role='voter' if i<=3 else 'learner')
                 for i,p in self.ports.items()]
        for node in self.ports:
            cfg=dict(mode='cluster-test',cluster_id=117,storage_node_id=node,
                data_dir=str(self.root/f'n{node}'),guard_socket=str(self.root/f'n{node}/guard.sock'),
                cluster_manifest=str(self.root/'cluster.manifest'),storage_nodes=storage,raft_members=members,
                raft_bind_address=f'127.0.0.2:{self.ports[node][2]}',raft_request_timeout_ms=1400)
            self.paths[node]=self.root/f'node{node}.json'
            self.paths[node].write_text(json.dumps(cfg))
            self.configs[node]=cfg
        prepared=subprocess.run([BINARY,f'--config={self.paths[1]}','--prepare-cluster'],capture_output=True,timeout=10)
        self.assertEqual(prepared.returncode,0,prepared.stderr)

    def cleanup(self):
        for process in self.processes.values():
            if process.poll() is None:process.terminate()
        for process in self.processes.values():
            try:process.wait(timeout=8)
            except subprocess.TimeoutExpired:process.kill();process.wait(timeout=5)
        failed=any(test is self for test,_ in self._outcome.result.failures+self._outcome.result.errors)
        if failed or os.environ.get('HG_TEST_VERBOSE') or any(p.returncode and p.returncode>0 for p in self.processes.values()):
            import sys
            for log in self.logs:
                log.flush();log.seek(0);print(log.read(),file=sys.stderr)
        for log in self.logs:log.close()
        if hasattr(self,'network'):self.network.close()

    def rpc(self,node,op,**fields):
        with socket.socket(socket.AF_UNIX) as s:
            s.settimeout(5);s.connect(self.configs[node]['guard_socket'])
            data=json.dumps(dict(op=op,**fields)).encode()
            s.sendall(struct.pack('!I',len(data))+data)
            return json.loads(exact(s,struct.unpack('!I',exact(s,4))[0]))

    def launch(self,node,initialize=False,fault=None):
        log=open(self.root/f'node{node}-log{len(self.logs)}','w+')
        self.logs.append(log)
        env=os.environ.copy()
        if fault:env.update(fault)
        self.processes[node]=subprocess.Popen([FAULT_BINARY if fault else BINARY,
            f'--config={self.paths[node]}']+(['--initialize'] if initialize else []),
            stdout=log,stderr=log,env=env)

    def wait(self,predicate,description,timeout=20):
        until=time.monotonic()+timeout
        last=None
        while time.monotonic()<until:
            try:
                last=predicate()
                if last:return last
            except (OSError,EOFError,KeyError):pass
            time.sleep(.04)
        self.fail(f'timed out waiting for {description}; last={last}, processes='+
            str({n:p.poll() for n,p in self.processes.items()}))

    def leader(self,exclude=()):
        def find():
            leaders=[]
            for n,p in self.processes.items():
                if n in exclude or p.poll() is not None:continue
                s=self.rpc(n,'raft_status')
                if s['leader'] and s['ready']:leaders.append(n)
            return leaders[0] if len(leaders)==1 else None
        return self.wait(find,'one elected ready leader')

    def faultable(self,node):
        return dict(HG_TEST_WRITE_FAILURE_FILE=str(self.root/f'failure-{node}'),
                    HG_TEST_CRASH_PHASE_FILE=str(self.root/f'crash-{node}'))

    def start_all(self,faults=False):
        for node in self.ports:self.launch(node,initialize=True,fault=self.faultable(node) if faults else None)
        leader=self.leader()
        self.wait(lambda:all(self.rpc(n,'raft_status')['ready'] for n in self.ports),'all verified replicas')
        return leader

    def stop(self,node,crash=False):
        p=self.processes[node]
        p.send_signal(signal.SIGKILL if crash else signal.SIGTERM)
        self.assertEqual(p.wait(timeout=10),-9 if crash else 0)

    def put(self,node,request='request-1',key='shared.key',value='original',success=True):
        result=self.rpc(node,'setting_put',request_id=request,key=key,value=value)
        if success:
            self.assertEqual(result['status'],0,result)
            self.assertEqual(result['outcome'],0,result)
        return result

    def replicated(self,index,nodes=None):
        nodes=list(self.ports if nodes is None else nodes)
        def same():
            states=[self.rpc(n,'metadata_digest') for n in nodes]
            return states if all(s['status']==0 and s['metadata_index']>=index for s in states) and len({s['digest'] for s in states})==1 else None
        return self.wait(same,'durable identical authoritative state')

    def test_initial_replication_and_reads(self):
        leader=self.start_all()
        result=self.put(leader)
        self.replicated(result['index'])
        for node in self.ports:
            # Status is deliberately cached/diagnostic; the live metadata digest
            # can observe a durable batch before the next status publication.
            state=self.wait(lambda:self.rpc(node,'raft_status') if
                self.rpc(node,'raft_status')['applied']>=result['index'] else None,'published durable applied position')
            self.assertEqual((state['voters'],state['quorum']),(3,2))
            self.assertGreaterEqual(state['applied'],result['index'])
            self.assertGreaterEqual(state['stored'],result['index'])
            self.assertGreaterEqual(state['committed'],result['index'])
            if node!=leader:
                rejected=self.rpc(node,'setting_get',key='shared.key')
                self.assertEqual(rejected['status'],-11)
                self.assertEqual(rejected['leader_id'],leader)
                self.assertEqual(self.put(node,value='illegal',success=False)['status'],-11)
                local=self.rpc(node,'setting_get_local',key='shared.key')
                self.assertEqual(local['consistency'],'local-diagnostic')
                self.assertEqual(local['value'],'original')
        current=self.rpc(leader,'setting_get',key='shared.key')
        self.assertEqual(current['consistency'],'linearizable')
        self.assertEqual(current['value'],'original')

    def test_failover_catchup_and_idempotency(self):
        leader=self.start_all()
        first=self.put(leader)
        self.replicated(first['index'])
        follower=next(n for n in self.ports if n!=leader)
        self.stop(follower,crash=True)
        last=first
        for i in range(6):last=self.put(leader,request=f'catchup-{i}',key=f'catchup.{i}',value=str(i))
        self.launch(follower)
        self.replicated(last['index'])
        self.stop(leader,crash=True)
        replacement=self.leader(exclude=[leader])
        replay=self.put(replacement)
        self.assertTrue(replay['replayed'])
        self.assertEqual(replay['original_index'],first['index'])
        conflict=self.put(replacement,value='conflicting',success=False)
        self.assertEqual((conflict['status'],conflict['outcome']),(0,6))
        last=self.put(replacement,request='after-election',key='new.key',value='new leader')
        self.launch(leader)
        self.replicated(last['index'])
        for node in self.ports:self.stop(node)
        for node in self.ports:self.launch(node)
        new=self.leader()
        self.replicated(last['index'])
        self.assertEqual(self.rpc(new,'setting_get',key='new.key')['value'],'new leader')
        self.put(new,request='after-all-restart',key='all.restarted',value='works')

    def test_partition_quorum_and_conflicting_requests(self):
        old=self.start_all();base=self.put(old);self.replicated(base['index'])
        self.network.isolate([old])
        with ThreadPoolExecutor(max_workers=2) as pool:
            minority=pool.submit(self.put,old,'partition-request','partition.key','minority',False)
            majority=self.leader(exclude=[old])
            winner=self.put(majority,'partition-request','partition.key','majority')
            self.assertNotEqual(minority.result(timeout=8)['status'],0)
        self.replicated(winner['index'],nodes=[n for n in self.ports if n!=old])
        stale=self.rpc(old,'setting_get_local',key='shared.key')
        self.assertEqual((stale['consistency'],stale['value']),('local-diagnostic','original'))
        self.assertNotEqual(self.rpc(old,'setting_get',key='shared.key')['status'],0)
        self.network.isolate([])
        new=self.leader();self.replicated(winner['index'])
        conflict=self.put(new,'partition-request','partition.key','minority',False)
        self.assertEqual((conflict['status'],conflict['outcome']),(0,6))
        self.assertEqual(self.rpc(new,'setting_get',key='partition.key')['value'],'majority')
        self.network.isolate(list(self.ports))
        with ThreadPoolExecutor(max_workers=3) as pool:
            attempts=list(pool.map(lambda n:self.put(n,'split-request','split.key',f'node-{n}',False),self.ports))
        self.assertTrue(all(r['status']!=0 for r in attempts),attempts)
        self.network.isolate([])
        elected=self.leader()
        healthy=self.put(elected,'healed-request','healed.key','healthy')
        self.replicated(healthy['index'])
        self.assertEqual(self.rpc(elected,'setting_get',key='healed.key')['value'],'healthy')

    def test_concurrent_clients(self):
        leader=self.start_all()
        with ThreadPoolExecutor(max_workers=8) as pool:
            results=list(pool.map(lambda i:self.put(leader,f'parallel-{i}',f'parallel.{i}',str(i)),range(24)))
        self.assertEqual(len({r['index'] for r in results}),24)
        self.replicated(max(r['index'] for r in results))
        # The same request identity sent with conflicting bodies to every node
        # can only be acknowledged through the elected leader.
        with ThreadPoolExecutor(max_workers=3) as pool:
            conflicts=list(pool.map(lambda n:self.put(n,'same-request','same.key',str(n),False),self.ports))
        successes=[r for r in conflicts if r['status']==0 and r.get('outcome')==0]
        self.assertEqual(len(successes),1)
        self.replicated(successes[0]['index'])

    def assert_failed_apply(self,node):
        self.assertEqual(self.processes[node].wait(timeout=10),74)
        import re
        log=next(log for log in reversed(self.logs) if f'node{node}-log' in str(log.name))
        log.flush();log.seek(0);text=log.read()
        match=re.search(r'phase=application_failed index=(\d+) stored=(\d+) committed=(\d+) applied=(\d+)',text)
        self.assertIsNotNone(match,text)
        index,stored,committed,applied=map(int,match.groups())
        self.assertGreaterEqual(stored,index);self.assertGreaterEqual(committed,index);self.assertLess(applied,index)
        self.assertNotIn('phase=before_response',text[text.index('phase=application_failed'):])
        return index

    def storage_failure(self,leader_failure):
        leader=self.start_all(faults=True)
        base=self.put(leader);self.replicated(base['index'])
        for outcome in ('before','after'):
            leader=self.leader()
            victim=leader if leader_failure else next(n for n in self.ports if n!=leader)
            flag=self.root/f'failure-{victim}';flag.write_text(outcome)
            request=f'failure-{leader_failure}-{outcome}'
            if leader_failure:
                with self.assertRaises((OSError,EOFError)):
                    self.put(leader,request,'failure.key',outcome)
            else:
                self.put(leader,request,'failure.key',outcome)
            index=self.assert_failed_apply(victim)
            surviving=[n for n in self.ports if n!=victim]
            new=self.leader(exclude=[victim])
            self.replicated(index,nodes=surviving)
            self.assertEqual(self.rpc(new,'setting_get',key='failure.key')['value'],outcome)
            if outcome=='before':
                # A supervisor restart with the same persistent write failure
                # must fail recovery again, never announce healthy application.
                self.launch(victim,fault=self.faultable(victim))
                self.assert_failed_apply(victim)
            flag.unlink()
            self.launch(victim,fault=self.faultable(victim))
            self.replicated(index)
            state=self.wait(lambda:self.rpc(victim,'raft_status') if self.rpc(victim,'raft_status')['ready'] else None,'verified failed-node recovery')
            self.assertGreaterEqual(state['application_failures'],2 if outcome=='before' else 1)
            retried=self.put(new,request,'failure.key',outcome)
            self.assertTrue(retried['replayed'])
            self.assertEqual(retried['original_index'],index)
            self.replicated(retried['index'])
            continued=self.put(new,request+'-new','continued.key','works')
            self.replicated(continued['index'])

    def test_follower_rocksdb_failures(self):self.storage_failure(False)
    def test_leader_rocksdb_failures(self):self.storage_failure(True)

    def test_committed_unapplied_recovery(self):
        leader=self.start_all(faults=True)
        for victim_is_leader in (False,True):
            leader=self.leader()
            victim=leader if victim_is_leader else next(n for n in self.ports if n!=leader)
            flag=self.root/f'crash-{victim}';flag.write_text('committed_before_apply')
            request=f'unapplied-{victim_is_leader}'
            if victim_is_leader:
                with self.assertRaises((OSError,EOFError)):
                    self.put(leader,request,'unapplied.key',request)
            else:self.put(leader,request,'unapplied.key',request)
            self.assertEqual(self.processes[victim].wait(timeout=10),-9)
            flag.unlink()
            new=self.leader(exclude=[victim])
            self.assertEqual(self.rpc(new,'setting_get',key='unapplied.key')['value'],request)
            retried=self.put(new,request,'unapplied.key',request)
            self.assertTrue(retried['replayed'])
            self.launch(victim,fault=self.faultable(victim));self.replicated(retried['index'])

    def fragment_fetch(self,node,stripe):
        with socket.create_connection(('127.0.0.1',self.ports[node][1]),timeout=3) as s:
            s.sendall(struct.pack('!IIQI',node,0,stripe,0))
            _,_,_,length=struct.unpack('!IIQI',exact(s,20))
            return exact(s,length)

    def test_independent_fragments_and_counters(self):
        leader=self.start_all();result=self.put(leader);self.replicated(result['index'])
        baseline=self.rpc(leader,'metadata_digest')['digest']
        expected={}
        for node in self.ports:
            allocations=[]
            for i in range(node):
                allocated=self.rpc(node,'fragment_allocate')
                self.assertEqual(allocated['consistency'],'node-local-physical')
                allocations.append(allocated['fragment_id'])
            self.assertEqual(allocations,[(node<<32)|i for i in range(1,node+1)])
            expected[node]=f'physical bytes only for node {node}'.encode()*100
            with socket.create_connection(('127.0.0.1',self.ports[node][1]),timeout=3) as s:
                s.sendall(struct.pack('!IIQI',node,0,42,len(expected[node]))+expected[node])
            self.wait(lambda:self.fragment_fetch(node,42)==expected[node],'local fragment persistence')
        for node in self.ports:self.stop(node,crash=True)
        for node in self.ports:self.launch(node)
        self.leader();self.replicated(result['index'])
        for node in self.ports:
            self.assertEqual(self.fragment_fetch(node,42),expected[node])
            self.assertEqual(self.rpc(node,'fragment_allocate')['fragment_id'],(node<<32)|(node+1))
            self.assertEqual(self.rpc(node,'metadata_digest')['digest'],baseline)

    def test_malformed_manifest_and_missing_history(self):
        manifest=self.root/'cluster.manifest';original=manifest.read_bytes()
        invalid=[original[:n] for n in (0,7,28,60,len(original)-1)]
        invalid += [original+b'extra',original[:5]+b'\xff'+original[6:],
                    original.replace(b'metadata1',b'../evil..')]
        for data in invalid:
            manifest.write_bytes(data)
            result=subprocess.run([BINARY,f'--config={self.paths[1]}','--initialize'],capture_output=True,timeout=10)
            self.assertNotEqual(result.returncode,0)
            self.assertFalse((self.root/'n1').exists())
        manifest.write_bytes(original)
        leader=self.start_all();committed=self.put(leader);self.replicated(committed['index'])
        victim=next(n for n in self.ports if n!=leader);self.stop(victim)
        raft=Path(self.configs[victim]['data_dir'])/'hive_guard_raft'
        for path in raft.iterdir():
            if path.name[0].isdigit() or path.name.startswith('open-'):path.unlink()
        result=subprocess.run([BINARY,f'--config={self.paths[victim]}'],capture_output=True,timeout=10)
        self.assertNotEqual(result.returncode,0)
        self.assertTrue(b'recovery refused' in result.stderr or b'history' in result.stderr)
        # A missing history may not be repaired by genesis installation either.
        result=subprocess.run([BINARY,f'--config={self.paths[victim]}','--initialize'],capture_output=True,timeout=10)
        self.assertNotEqual(result.returncode,0)
        self.assertIn(b'existing data preserved',result.stderr)

    def test_manifest_and_membership_safety(self):
        manifest=self.root/'cluster.manifest';original=manifest.read_bytes()
        again=subprocess.run([BINARY,f'--config={self.paths[1]}','--prepare-cluster'],capture_output=True,timeout=10)
        self.assertNotEqual(again.returncode,0);self.assertEqual(manifest.read_bytes(),original)
        import copy
        saved=copy.deepcopy(self.configs[3])
        for change in ('cluster','role'):
            bad=copy.deepcopy(saved)
            if change=='cluster':bad['cluster_id']+=1
            else:bad['raft_members'][1]['role']='learner'
            self.paths[3].write_text(json.dumps(bad))
            refused=subprocess.run([BINARY,f'--config={self.paths[3]}','--initialize'],capture_output=True,timeout=10)
            self.assertNotEqual(refused.returncode,0)
            self.assertIn(b'matching cluster identity and full membership',refused.stderr)
            self.assertFalse((self.root/'n3').exists())
        # Array order is not a membership change; canonical encoding is by ID.
        saved['storage_nodes'].reverse();saved['raft_members'].reverse()
        self.paths[3].write_text(json.dumps(saved));self.configs[3]=saved
        leader=self.start_all();last=self.put(leader);self.replicated(last['index'])
        for op in ('membership_change','join_node','set_node_to_learner','snapshot'):
            self.assertEqual(self.rpc(leader,op)['status'],-95)
        self.stop(3)
        def tree():
            return {str(p.relative_to(self.root/'n3')):hashlib.sha256(p.read_bytes()).hexdigest()
                    for p in (self.root/'n3').rglob('*') if p.is_file()}
        before=tree()
        # A new artifact with identical visible IDs/endpoints is still a distinct
        # genesis and cannot silently replace the persisted group binding.
        alternative=self.root/'different.manifest'
        altered=copy.deepcopy(saved);altered['cluster_manifest']=str(alternative)
        self.paths[3].write_text(json.dumps(altered))
        prep=subprocess.run([BINARY,f'--config={self.paths[3]}','--prepare-cluster'],capture_output=True,timeout=10)
        self.assertEqual(prep.returncode,0,prep.stderr)
        refused=subprocess.run([BINARY,f'--config={self.paths[3]}'],capture_output=True,timeout=10)
        self.assertNotEqual(refused.returncode,0);self.assertEqual(tree(),before)
        # Fresh unrelated group at the same advertised peer identity must be
        # rejected on the actual transport, before any Raft vote/log traffic.
        altered['data_dir']=str(self.root/'rogue3');altered['guard_socket']=str(self.root/'rogue3/guard.sock')
        self.paths[3].write_text(json.dumps(altered));self.configs[3]=altered
        self.launch(3,initialize=True)
        self.wait(lambda:self.rpc(3,'raft_status'),'diagnostic socket on isolated unrelated group')
        time.sleep(3)
        self.assertFalse(self.rpc(3,'raft_status')['ready'])
        self.assertNotEqual(self.put(3,'rogue','rogue.key','bad',False)['status'],0)
        majority=self.leader(exclude=[3])
        healthy=self.put(majority,'reject-rogue','safe.key','healthy')
        self.stop(3)
        self.logs[-1].flush();self.logs[-1].seek(0)
        self.assertIn('cluster identity/membership preface mismatch',self.logs[-1].read())
        self.assertEqual(tree(),before)
        self.configs[3]=saved;self.paths[3].write_text(json.dumps(saved));self.launch(3)
        self.replicated(healthy['index'])


class FourNodeCluster(Cluster):
    count=4
    # Run just this dedicated topology check, without repeating the three-node
    # fault matrix. Inherit fixture/helpers, not its test methods.
    def test_four_storage_three_voters(self):
        leader=self.start_all();self.assertIn(leader,(1,2,3))
        first=self.put(leader);self.replicated(first['index'])
        for node in self.ports:
            state=self.rpc(node,'raft_status');self.assertEqual((state['voters'],state['quorum']),(3,2))
        self.stop(4,crash=True)
        second=self.put(leader,'without-learner','topology.key','learner is not a voter')
        self.replicated(second['index'],nodes=[1,2,3])
        self.stop(leader,crash=True)
        elected=self.leader(exclude=[leader,4])
        third=self.put(elected,'two-survivors','two.key','quorum is two')
        self.launch(leader);self.launch(4);self.replicated(third['index'])

# unittest discovers inherited test methods too; preserve only the dedicated
# four-node topology test on this subclass.
for _name in list(vars(Cluster)):
    if _name.startswith('test_'):setattr(FourNodeCluster,_name,None)


if __name__=='__main__':unittest.main(verbosity=2)
