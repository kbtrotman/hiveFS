"""Reporting-only tests, never consensus substitutes."""
import unittest
from pathlib import Path
from run_stage0_tests import suite_result,totals,skipped,SUITES as BASE
from run_stage1_tests import STAGE1_SUITES
class Stage1Reporting(unittest.TestCase):
    def test_inventory_unique_and_delegates_stage0(self):
        all_=BASE+STAGE1_SUITES;self.assertEqual(len(all_),len({r[0] for r in all_}));self.assertEqual(len(BASE),11)
        for _,script,_ in all_:self.assertTrue((Path(__file__).parent/script).is_file(),script)
    def test_stage1_complete_and_targeted_status(self):
        result=suite_result('p',0,'Ran 3 tests in 1s\n\nOK\n',1,Path('p'));result['case_kind']='process'
        full=totals([result],True,True,'stage1_accepted');self.assertTrue(full['stage1_accepted']);self.assertEqual(full['process_cases']['passed'],3)
        self.assertFalse(totals([result],True,False,'stage1_accepted')['stage1_accepted'])
    def test_skip_is_not_pass(self):self.assertFalse(totals([skipped('p','dependency')],True,True,'stage1_accepted')['stage1_accepted'])
    def test_warning_and_static_summaries_not_assertion_counts(self):
        r=suite_result('c',0,'x.c: warning: example\nPASS static condition\n',1,Path('p'));t=totals([r],True,True)
        self.assertEqual(t['build_warning_lines'],1);self.assertEqual(t['c_static_pass_summary_count'],1);self.assertEqual(t['python_cases']['executed'],0)
    def test_sanitizer_failure_cannot_pass(self):
        r=suite_result('p',0,'ERROR: AddressSanitizer: example\n',1,Path('p'));self.assertFalse(totals([r],True,True,'stage1_accepted')['stage1_accepted'])
if __name__=='__main__':unittest.main(verbosity=2)
