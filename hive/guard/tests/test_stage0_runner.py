"""Verify acceptance accounting; these are reporting tests, not consensus mocks."""
from pathlib import Path
import tempfile
import unittest
from run_stage0_tests import unittest_results,suite_result,skipped,totals,sanitizer_logs
class AcceptanceReporting(unittest.TestCase):
    def test_python_case_pass_fail_and_skip_counts(self):
        log="test_optional ... skipped 'missing dependency'\n\nRan 5 tests in 0.1s\n\nFAILED (failures=1, errors=1, skipped=1)\n"
        result=unittest_results(log)[0]
        self.assertEqual((result['executed'],result['passed'],result['failures'],result['errors'],result['skipped']),(5,2,1,1,1))
        self.assertIn('missing dependency',result['skip_reasons'][0])
    def test_sanitizer_diagnostic_fails_even_on_zero_exit(self):
        result=suite_result('probe',0,'test.c:1: runtime error: overflow\n',.1,Path('probe.log'))
        self.assertEqual(result['status'],'failed');self.assertFalse(totals([result],True,True)['stage0_accepted'])
    def test_captured_child_sanitizer_artifact_cannot_be_hidden(self):
        with tempfile.TemporaryDirectory() as tmp:
            path=Path(tmp);self.assertEqual(sanitizer_logs(path),'')
            (path/'ubsan.123').write_text('child.c:1: runtime error: overflow\n')
            result=suite_result('expected CLI error',0,sanitizer_logs(path),.1,path/'runner.log')
            self.assertEqual(result['status'],'failed');self.assertEqual(result['sanitizer_diagnostics'],1)
    def test_missing_dependency_is_skip_and_prevents_acceptance(self):
        result=skipped('network','required socket permission unavailable')
        total=totals([result],True,True)
        self.assertEqual(total['skipped_suites'],1);self.assertFalse(total['stage0_accepted']);self.assertIn('permission',result['reason'])
    def test_targeted_and_skipped_cases_cannot_claim_complete_acceptance(self):
        passed=suite_result('probe',0,'Ran 2 tests in 0.1s\n\nOK\n',.1,Path('probe.log'))
        self.assertTrue(totals([passed],True,True)['stage0_accepted']);self.assertFalse(totals([passed],True,False)['stage0_accepted'])
        partial=suite_result('probe',0,'Ran 2 tests in 0.1s\n\nOK (skipped=1)\n',.1,Path('probe.log'))
        self.assertFalse(totals([partial],True,True)['stage0_accepted'])
if __name__=='__main__':unittest.main(verbosity=2)
