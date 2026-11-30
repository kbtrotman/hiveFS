"""Actual accepted/current libraft clusters with real completion-delay injection."""
import os,re,unittest,json,shutil
from pathlib import Path
from unittest.mock import patch
from concurrent.futures import ThreadPoolExecutor
import test_cluster_integration as cluster
OLD=os.environ['HG_S16A_BINARY'];OLD_FAULT=os.environ['HG_STAGE1_OLD_FAULT']
class Ordering(cluster.Cluster):
    def setUp(self):
        if self._testMethodName=='test_original_failure_with_actual_accepted_binary':
            with patch.object(cluster,'BINARY',OLD):super().setUp()
        else:super().setUp()
        for n,cfg in self.configs.items():cfg['raft_request_timeout_ms']=4000;self.paths[n].write_text(__import__('json').dumps(cfg))
        self.addCleanup(self.save_evidence)
        original=self.faultable;self.faultable=lambda n:dict(original(n),HG_TEST_RAFT_DELAY_FILE=str(self.root/f'delay-{n}'))
    def save_evidence(self):
        if not os.environ.get('HG_ACCEPTANCE_CASE_EVIDENCE'):return
        destination=Path(os.environ['HG_ACCEPTANCE_CASE_EVIDENCE'])/self._testMethodName;destination.mkdir(parents=True,exist_ok=True)
        for log in self.logs:log.flush()
        for file in self.root.glob('node*-log*'):shutil.copyfile(file,destination/file.name)
        text=self.logs_text()
        summary=dict(case=self._testMethodName,actual_worker_delays=text.count('real libuv worker completion delayed'),deferred_hints=text.count('phase=durable_ack_deferred'),application_failures=re.findall(r'phase=application_failed index=(\d+) stored=(\d+) committed=(\d+) applied=(\d+)',text),actual_apply_positions=re.findall(r'phase=committed_before_apply index=(\d+) stored=(\d+)',text))
        (destination/'observations.json').write_text(json.dumps(summary,indent=2)+'\n')
    def logs_text(self):
        for log in self.logs:log.flush()
        return ''.join(p.read_text() for p in self.root.glob('node*-log*'))
    def test_original_failure_with_actual_accepted_binary(self):
        # Preparation and every peer use accepted S1-6A, including its v9 preface.
        # Current test wrappers only delay completion of real worker I/O.
        with patch.object(cluster,'BINARY',OLD),patch.object(cluster,'FAULT_BINARY',OLD_FAULT):
            leader=self.start_all(faults=True)
        self.put(leader);(self.root/f'delay-{leader}').write_text('350')
        with self.assertRaises((OSError,EOFError)):self.put(leader,'delayed-old','old.key','value')
        self.assertEqual(self.processes[leader].wait(timeout=12),74)
        text=self.logs_text();self.assertIn('invalid actual Raft position',text);self.assertIn('real libuv worker completion delayed',text)
        matches=re.findall(r'phase=application_failed index=(\d+) stored=(\d+) committed=(\d+) applied=(\d+)',text)
        self.assertTrue(any(int(index)>int(stored) and int(applied)<int(index) for index,stored,_,applied in matches))
        print('PASS actual fc47dd5c binary reproduces committed-before-local-confirmation fail-stop; no successful metadata acknowledgment')
    def test_current_repeated_delay_term_change_quorum_and_recovery(self):
        leader=self.start_all(faults=True);initial=self.put(leader);flag=self.root/f'delay-{leader}';flag.write_text('175')
        for i in range(8):last=self.put(leader,f'delay-{i}',f'delay.{i}',str(i))
        self.assertIsNone(self.processes[leader].poll());self.replicated(last['index'])
        flag.write_text('1000');before=self.logs_text().count('real libuv worker completion delayed')
        with ThreadPoolExecutor(max_workers=1) as pool:
            pending=pool.submit(self.rpc,leader,'setting_put',request_id='pending-delay',key='pending',value='same')
            self.wait(lambda:self.logs_text().count('real libuv worker completion delayed')>before,'actual local I/O completion held')
            self.network.isolate([leader]);replacement=self.leader(exclude=[leader]);term=self.rpc(replacement,'raft_status')['term']
            recovered=self.put(replacement,'pending-delay','pending','same');flag.unlink();outcome=pending.result(timeout=8)
        # A new minority-only operation cannot succeed; no fake quorum is used.
        self.assertNotEqual(self.rpc(leader,'setting_put',request_id='minority',key='minority',value='x')['status'],0)
        self.network.isolate([]);self.replicated(recovered['index'])
        self.wait(lambda:self.rpc(leader,'raft_status')['term']>=term and not self.rpc(leader,'raft_status')['leader'],'old leader observes higher term')
        self.assertIsNone(self.processes[leader].poll());self.assertTrue(self.put(replacement,'pending-delay','pending','same')['replayed'])
        if outcome['status']==0:self.assertEqual(outcome['original_index'],recovered['original_index'])
        text=self.logs_text();self.assertIn('phase=durable_ack_deferred',text)
        for index,stored in re.findall(r'phase=committed_before_apply index=(\d+) stored=(\d+)',text):self.assertGreaterEqual(int(stored),int(index))
        self.stop(leader,crash=True);self.launch(leader);self.replicated(recovered['index']);self.assertEqual(self.rpc(replacement,'setting_get',key='pending')['value'],'same')
        print('PASS actual current repeated175ms/local1000ms completion delays, native retry progress, higher-term leadership replacement, minority refusal and same-store recovery')
for name in vars(cluster.Cluster):
    if name.startswith('test_'):setattr(Ordering,name,None)
if __name__=='__main__':unittest.main(verbosity=2)
