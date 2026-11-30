#!/usr/bin/env python3
"""Complete Stage 0 and foundational Stage 1 acceptance, using one reporting engine."""
from run_stage0_tests import main,SUITES as STAGE0_SUITES
STAGE1_SUITES=[
    ('stage1-reporting','test_stage1_runner.py','none'),
    ('stage1-source-audit','test_stage1_audit.py','none'),
    ('filesystem-codecs','run_fs_codec_tests.sh','none'),
    ('filesystem-graph-checkpoints','run_fs_graph_tests.sh','none'),
    ('filesystem-recovery','run_fs_recovery_tests.sh','cluster'),
    ('filesystem-volumes','run_fs_volume_tests.sh','cluster'),
    ('filesystem-reads','run_fs_read_tests.sh','cluster'),
    ('filesystem-create','run_fs_create_tests.sh','cluster'),
    ('filesystem-special-attributes','run_fs_special_tests.sh','cluster'),
    ('filesystem-link-rename','run_fs_namespace_tests.sh','cluster'),
    ('filesystem-retained-replacement','run_fs_lifecycle_tests.sh','cluster'),
    ('integrated-namespace','run_stage1_integrated_tests.sh','cluster'),
    ('consensus-ordering','run_stage1_ordering_tests.sh','cluster'),
]
if __name__=='__main__':
    import sys
    sys.exit(main(suites=STAGE0_SUITES+STAGE1_SUITES,stage=1,notes=[
        'Stage 0 suite inventory is imported, not copied. All Stage 1 operation runners and integrated real-process workloads run.',
        'Process cases count unittest cases in CLI/network suites, not daemon spawns. C/static checks are runner status and PASS summaries, never invented assertion counts.',
        'Exact committed-tree provenance and final acceptance results are archived outside Git; owner edits are never copied into isolated verification.']))
