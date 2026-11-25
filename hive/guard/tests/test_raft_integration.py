"""Real daemon, real libraft 0.22.1, real RocksDB; no cluster/mocks required."""
import hashlib
import json
import os
from pathlib import Path
import signal
import socket
import struct
import subprocess
import tempfile
import time
import unittest

BINARY = os.environ['HIVE_GUARD_BINARY']
FAULT_BINARY = os.environ.get('HIVE_GUARD_FAULT_BINARY', BINARY)


def exact(sock, n):
    data = b''
    while len(data) < n:
        chunk = sock.recv(n-len(data))
        if not chunk:
            raise EOFError('guard closed connection without a success response')
        data += chunk
    return data


class RealRaft(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory(prefix='hg-raft-', dir='/tmp')
        self.addCleanup(self.tmp.cleanup)
        self.root = Path(self.tmp.name)
        self.data = self.root/'node'
        self.sock = self.data/'guard.sock'
        holders = [socket.socket() for _ in range(3)]
        for s in holders:
            s.bind(('127.0.0.1',0))
        self.ports = [s.getsockname()[1] for s in holders]
        for s in holders:
            s.close()
        self.config = dict(mode='development', cluster_id=73, storage_node_id=1,
            data_dir=str(self.data), guard_socket=str(self.sock),
            storage_nodes=[dict(id=1,address='127.0.0.1',guard_port=self.ports[0],
                                stripe_port=self.ports[1],capacity_bytes=1<<40)],
            raft_members=[dict(id=1,address=f'127.0.0.1:{self.ports[2]}',role='voter')])
        self.path = self.root/'config.json'
        self.path.write_text(json.dumps(self.config))
        self.process = None
        self.logs = []
        self.addCleanup(self.cleanup_process)

    def cleanup_process(self):
        if self.process and self.process.poll() is None:
            self.process.kill()
            self.process.wait(timeout=10)
        if os.environ.get("HG_TEST_VERBOSE") or (self.process and self.process.returncode and self.process.returncode > 0):
            import sys
            for log in self.logs:
                log.flush(); log.seek(0); print(log.read(),file=sys.stderr)
        for log in self.logs:
            log.close()

    def rpc(self, op, **fields):
        with socket.socket(socket.AF_UNIX) as sock:
            sock.settimeout(10)
            sock.connect(str(self.sock))
            data = json.dumps(dict(op=op,**fields)).encode()
            sock.sendall(struct.pack('!I',len(data))+data)
            return json.loads(exact(sock,struct.unpack('!I',exact(sock,4))[0]))

    def start(self, initialize=False, fault=None):
        log = open(self.root/f'log-{len(self.logs)}','w+')
        self.logs.append(log)
        env = os.environ.copy()
        if fault:
            env.update(fault)
        self.process = subprocess.Popen([FAULT_BINARY if fault else BINARY,
                f'--config={self.path}']+(['--initialize'] if initialize else []),
                stdout=log,stderr=log,env=env)
        until = time.monotonic()+25
        while time.monotonic() < until:
            if self.process.poll() is not None:
                log.flush(); log.seek(0)
                self.fail(f'guard exited {self.process.returncode}: {log.read()}')
            try:
                status = self.rpc('raft_status')
                if status['ready'] and status['leader']:
                    return status
            except (OSError,EOFError):
                pass
            time.sleep(.03)
        self.fail('no real Raft leadership/readiness within 25 seconds')

    def stop(self, crash=False):
        self.process.send_signal(signal.SIGKILL if crash else signal.SIGTERM)
        rc = self.process.wait(timeout=10)
        self.assertEqual(rc,-9 if crash else 0)

    def put(self, request='request-1', key='test.key', value='original'):
        result = self.rpc('setting_put',request_id=request,key=key,value=value)
        self.assertEqual(result['status'],0,result)
        return result

    def get(self,key='test.key'):
        return self.rpc('setting_get',key=key)

    def test_lifecycle_and_idempotency(self):
        self.start(initialize=True)
        first = self.put()
        self.assertEqual(first['outcome'],0)
        status = self.rpc('raft_status')
        self.assertGreaterEqual(status['stored'],first['index'])
        self.assertGreaterEqual(status['committed'],first['index'])
        self.assertGreaterEqual(status['applied'],first['index'])
        self.assertEqual(status['metadata_index'],first['index'])
        self.assertEqual(self.get()['value'],'original')
        self.stop()
        status = self.start()
        self.assertEqual(status['metadata_index'],first['index'])
        self.assertEqual(self.get()['value'],'original')
        replay = self.put()
        self.assertTrue(replay['replayed'])
        self.assertEqual(replay['original_index'],first['index'])
        self.assertGreater(replay['index'],first['index'])
        conflict = self.put(value='different')
        self.assertEqual(conflict['outcome'],6)
        self.assertEqual(self.get()['value'],'original')
        second = self.put(request='request-2',value='new')
        self.assertEqual(second['outcome'],0)
        self.stop(crash=True)
        status = self.start()
        self.assertEqual(status['metadata_index'],second['index'])
        self.assertEqual(self.get()['value'],'new')
        replay = self.put(request='request-2',value='new')
        self.assertTrue(replay['replayed'])
        self.put(request='request-3',key='after.crash',value='works')
        self.assertEqual(self.get('after.crash')['value'],'works')
        self.stop()

    def test_unsafe_endpoints_closed_and_fragments_survive(self):
        self.start(initialize=True)
        for op in ('put_inode','put_block','rename','join_node','snapshot','setting_update'):
            self.assertEqual(self.rpc(op)['status'],-95)
        # Inter-node control endpoints cannot reach old SQL/namespace handlers.
        for magic in (0x48544D44,0x48535455,0x48535453,0x53584652,0x48474A4E):
            with socket.create_connection(('127.0.0.1',self.ports[1])) as peer:
                peer.settimeout(2)
                peer.sendall(struct.pack('!I',magic))
                try:
                    self.assertEqual(peer.recv(1),b'')
                except ConnectionResetError:
                    pass  # close with unread rejected bytes may send TCP RST
        # Existing fragment protocol is unchanged, physically local data only.
        payload = b'local development fragment\0'*100
        header = struct.pack('!IIQI',1,0,42,len(payload))
        # The existing wire header is packed; its explicit size remains 20.
        with socket.create_connection(('127.0.0.1',self.ports[1])) as s:
            s.sendall(header+payload)
        time.sleep(.15)
        self.stop(crash=True)
        self.start()
        with socket.create_connection(('127.0.0.1',self.ports[1])) as s:
            s.sendall(struct.pack('!IIQI',1,0,42,0))
            reply = exact(s,20)
            node,shard,stripe,length = struct.unpack('!IIQI',reply)
            self.assertEqual((node,shard,stripe),(1,0,42))
            self.assertEqual(exact(s,length),payload)
        # Shutdown cancels a partially received physical request and joins the
        # listener before closing RocksDB.
        with socket.create_connection(('127.0.0.1',self.ports[1])) as slow:
            slow.sendall(b'\0')
            self.stop()

    def test_refuses_reinitialization_and_mismatched_bindings(self):
        self.start(initialize=True); self.put(); self.stop()
        def hashes():
            return {str(p.relative_to(self.data)):hashlib.sha256(p.read_bytes()).hexdigest()
                    for p in self.data.rglob('*') if p.is_file()}
        before = hashes()
        result = subprocess.run([BINARY,f'--config={self.path}','--initialize'],capture_output=True,timeout=10)
        self.assertNotEqual(result.returncode,0)
        self.assertIn(b'existing data preserved',result.stderr)
        self.assertEqual(hashes(),before)
        self.config['cluster_id'] += 1
        self.path.write_text(json.dumps(self.config))
        result = subprocess.run([BINARY,f'--config={self.path}'],capture_output=True,timeout=10)
        self.assertNotEqual(result.returncode,0)
        self.assertIn(b'recovery refused',result.stderr)
        self.assertEqual(hashes(),before)

    def test_concurrent_requests(self):
        from concurrent.futures import ThreadPoolExecutor
        self.start(initialize=True)
        def submit(i):
            return self.put(request=f'parallel-{i}',key=f'key.{i}',value=str(i))
        with ThreadPoolExecutor(max_workers=8) as pool:
            results = list(pool.map(submit, range(24)))
        self.assertEqual(len({r['index'] for r in results}),24)
        self.stop(crash=True); self.start()
        for i in range(24):
            self.assertEqual(self.get(f'key.{i}')['value'],str(i))
        self.stop()

    def test_missing_history_and_interrupted_initialization_refused(self):
        self.start(initialize=True); self.put(); self.stop()
        raft_dir = self.data/'hive_guard_raft'
        # Remove only test-owned Raft log segments while preserving bindings and
        # term/vote metadata. Never repair/re-bootstrap from an existing DB.
        for path in raft_dir.iterdir():
            if path.name[0].isdigit() or path.name.startswith('open-'):
                path.unlink()
        result = subprocess.run([BINARY,f'--config={self.path}'],capture_output=True,timeout=10)
        self.assertNotEqual(result.returncode,0)
        self.assertTrue(b'recovery refused' in result.stderr or b'history' in result.stderr)
        marker = self.data/'hivefs-initialized-v1'
        marker.unlink()
        result = subprocess.run([BINARY,f'--config={self.path}'],capture_output=True,timeout=10)
        self.assertNotEqual(result.returncode,0)
        self.assertIn(b'interrupted initialization',result.stderr)

    def test_crash_boundaries(self):
        for phase in ('before_proposal','log_before_persist','log_persisted_before_commit','committed_before_apply',
                      'before_rocksdb','rocksdb_applied','before_response','response_sent'):
            with self.subTest(phase=phase):
                # Each boundary uses a fresh real store and cluster identity.
                self.start(initialize=True); self.stop()
                self.start(fault={'HG_TEST_CRASH_PHASE':phase})
                response = None
                try:
                    response = self.put()
                except (EOFError,OSError):
                    pass
                self.assertEqual(self.process.wait(timeout=10),-9)
                if phase != 'response_sent':
                    self.assertIsNone(response,'success arrived before the selected failure boundary')
                self.start()
                if phase in ('before_proposal','log_before_persist'):
                    self.assertEqual(self.get()['status'],-2)
                    result = self.put()
                    self.assertFalse(result['replayed'])
                else:
                    self.assertEqual(self.get()['value'],'original')
                    self.assertTrue(self.put()['replayed'])
                self.put(request='after-recovery',key='new.key',value='healthy')
                self.stop()
                # Delete only this test-owned disposable directory, between cases.
                import shutil
                shutil.rmtree(self.data)

    def test_persistence_failure_never_acknowledged(self):
        for outcome in ('before','after'):
            with self.subTest(outcome=outcome):
                self.start(initialize=True); self.stop()
                self.start(fault={'HG_TEST_WRITE_FAILURE':outcome})
                with self.assertRaises((EOFError,OSError)):
                    self.put()
                self.assertEqual(self.process.wait(timeout=10),74)
                self.logs[-1].flush(); self.logs[-1].seek(0)
                log = self.logs[-1].read()
                self.assertIn('application_failed',log)
                self.assertNotIn('phase=before_response',log)
                import re
                match = re.search(r'phase=application_failed index=(\d+) stored=(\d+) committed=(\d+) applied=(\d+)',log)
                self.assertIsNotNone(match)
                index,stored,committed,applied = map(int,match.groups())
                self.assertGreaterEqual(stored,index)
                self.assertGreaterEqual(committed,index)
                self.assertLess(applied,index)
                self.start()
                self.assertEqual(self.get()['value'],'original')
                self.assertTrue(self.put()['replayed'])
                self.put(request='new',value='new')
                self.stop()
                import shutil
                shutil.rmtree(self.data)


if __name__ == '__main__':
    unittest.main(verbosity=2)
