#!/usr/bin/env python3
"""One acceptance entry point; delegates to existing runners and retains evidence."""
import argparse
import datetime
import json
import os
from pathlib import Path
import platform
import re
import shutil
import signal
import socket
import subprocess
import sys
import tempfile
import time

GUARD=Path(__file__).resolve().parents[1]
# A suite is one existing runner invocation, not a fabricated count of C asserts.
SUITES=[
    ('runner-reporting','test_stage0_runner.py','none'),
    ('configuration','run_config_tests.sh','none'),
    ('command-codec','run_raft_codec_tests.sh','none'),
    ('metadata-transactions','run_metadata_txn_tests.sh','none'),
    ('single-node-raft','run_raft_integration_tests.sh','local'),
    ('multi-node-cluster','run_cluster_tests.sh','cluster'),
    ('metadata-routing-fences','run_metadata_routing_tests.sh','cluster'),
    ('checkpoints','run_snapshot_tests.sh','cluster'),
    ('allocation','run_allocation_tests.sh','cluster'),
    ('ec-placement-physical','run_erasure_code_tests.sh','local'),
    ('stage0-safeguards','run_raft_integration_tests.sh','local'),
]
SAN_REPORT=re.compile(r'ERROR: (?:AddressSanitizer|LeakSanitizer)|UndefinedBehaviorSanitizer|runtime error:|AddressSanitizer:DEADLYSIGNAL|LeakSanitizer has encountered')

def unittest_results(log):
    results=[]
    for match in re.finditer(r'^Ran (\d+) tests? in [^\n]+\n\s*\n(OK[^\n]*|FAILED[^\n]*)',log,re.M):
        total=int(match[1]);summary=match[2]
        def amount(label):
            value=re.search(r'\b'+label+r'=(\d+)',summary);return int(value[1]) if value else 0
        skipped=amount('skipped');failures=amount('failures');errors=amount('errors')
        reasons=re.findall(r"^.*?\.\.\. skipped (.*)$",log,re.M)
        results.append(dict(executed=total,passed=max(0,total-failures-errors-skipped),failures=failures,
                            errors=errors,skipped=skipped,skip_reasons=reasons,summary=summary))
    return results

def suite_result(name,returncode,log,elapsed,path,reason=None):
    python=unittest_results(log);diagnostics=SAN_REPORT.findall(log)
    failed=returncode!=0 or bool(diagnostics) or any(r['failures'] or r['errors'] for r in python)
    return dict(name=name,status='failed' if failed else 'passed',exit_code=returncode,
                duration_seconds=round(elapsed,3),log=str(path),reason=reason or ('sanitizer diagnostic' if diagnostics else None),
                python=python,c_pass_summaries=re.findall(r'^PASS (.+)$',log,re.M),sanitizer_diagnostics=len(diagnostics),build_warnings=re.findall(r'^.*warning:.*$',log,re.M))

def skipped(name,reason):
    return dict(name=name,status='skipped',reason=reason,duration_seconds=0,python=[],c_pass_summaries=[])

def sanitizer_logs(directory):
    """Capture diagnostics even when an expected-error CLI test swallows stderr."""
    return '\n'.join(f'\nSanitizer artifact {path.name}:\n'+path.read_text(errors='replace')
                     for path in sorted(directory.iterdir()) if path.is_file())

def totals(results,build_ok,full,acceptance_key='stage0_accepted'):
    counts={label:sum(r['status']==label for r in results) for label in ('passed','failed','skipped')}
    cases=dict(executed=0,passed=0,failures=0,errors=0,skipped=0)
    for result in results:
        for run in result['python']:
            for field in cases:cases[field]+=run[field]
    process_cases={field:sum(run[field] for result in results if result.get('case_kind')=='process' for run in result['python']) for field in cases}
    return dict(process_cases=process_cases,c_static_pass_summary_count=sum(len(r['c_pass_summaries']) for r in results),runtime_sanitizer_diagnostics=sum(r.get('sanitizer_diagnostics',0) for r in results),build_warning_lines=sum(len(r.get('build_warnings',[])) for r in results),planned_suites=len(results),executed_suites=counts['passed']+counts['failed'],
                passed_suites=counts['passed'],failed_suites=counts['failed'],skipped_suites=counts['skipped'],
                python_cases=cases,**{acceptance_key:bool(full and build_ok and not counts['failed'] and not counts['skipped'] and not cases['skipped'])})

def execute(command,env,path,timeout):
    start=time.monotonic();reason=None
    with path.open('w') as log:
        try:process=subprocess.Popen(command,cwd=GUARD,env=env,stdout=log,stderr=subprocess.STDOUT,start_new_session=True)
        except OSError as error:
            reason='cannot start command: '+str(error);log.write(reason+'\n');return 127,time.monotonic()-start,reason
        try:code=process.wait(timeout=timeout)
        except (subprocess.TimeoutExpired,KeyboardInterrupt) as error:
            reason='interrupted' if isinstance(error,KeyboardInterrupt) else f'timed out after {timeout} seconds'
            try:os.killpg(process.pid,signal.SIGTERM)
            except ProcessLookupError:pass
            try:process.wait(timeout=5)
            except subprocess.TimeoutExpired:
                try:os.killpg(process.pid,signal.SIGKILL)
                except ProcessLookupError:pass
                process.wait(timeout=5)
            code=130 if reason=='interrupted' else 124
    return code,time.monotonic()-start,reason

def permissions():
    result={'local':True,'cluster':True,'reasons':{}}
    try:
        with socket.socket() as peer:peer.bind(('127.0.0.1',0))
        with tempfile.TemporaryDirectory(prefix='hg-stage0-probe-',dir='/tmp') as directory:
            with socket.socket(socket.AF_UNIX) as peer:peer.bind(str(Path(directory)/'probe.sock'))
    except OSError as error:
        result['local']=result['cluster']=False;result['reasons']['local']=str(error)
    if result['local']:
        try:
            with socket.socket() as peer:peer.bind(('127.0.0.2',0))
        except OSError as error:result['cluster']=False;result['reasons']['cluster']=str(error)
    return result

def environment(sanitize):
    # Isolate test configuration/fault selection; never print inherited values.
    env={k:v for k,v in os.environ.items() if not k.startswith(('HIVEFS_','HG_TEST_')) and k not in
         ('HG_ALLOCATION_TESTS','HG_MUTATION_FENCES','HG_RAFT_TEST_MODULE','HIVE_GUARD_BINARY','HIVE_GUARD_FAULT_BINARY',
          'WRAP_LISTEN_ADDR','WRAP_LISTEN_PORT','WRAP_IDLE_TIMEOUT_MS','HIVE_GUARD_DISABLE_EC')}
    env['SANITIZE']='1' if sanitize else '0';env['HIVE_GUARD_BINARY']=str(GUARD/'hive_guard')
    if sanitize:
        env['ASAN_OPTIONS']=env.get('ASAN_OPTIONS','')+':detect_leaks=1:halt_on_error=1:abort_on_error=1'
        env['UBSAN_OPTIONS']=env.get('UBSAN_OPTIONS','')+':halt_on_error=1:print_stacktrace=1'
    return env

def main(argv=None,*,suites=None,stage=0,notes=()):
    suites=SUITES if suites is None else suites
    acceptance_key=f'stage{stage}_accepted'
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--sanitize',action='store_true',default=os.environ.get('SANITIZE')=='1')
    parser.add_argument('--output-dir',type=Path,help='new artifact directory; defaults to a private directory under /tmp')
    parser.add_argument('--suite',action='append',choices=[s[0] for s in suites],help='targeted rerun; does not declare full acceptance')
    parser.add_argument('--list',action='store_true',help='list suites without building/running/writing evidence')
    parser.add_argument('--timeout',type=int,default=900,help='watchdog seconds per runner (default 900)')
    args=parser.parse_args(argv)
    if args.list:
        for name,script,network in suites:print(f'{name}: {script} (sockets: {network})')
        return 0
    if args.timeout<1:parser.error('--timeout must be positive')
    if args.output_dir:
        output=args.output_dir.expanduser().absolute()
        try:output.mkdir(parents=True,mode=0o700,exist_ok=False)
        except FileExistsError:parser.error('output directory already exists; refuse to overwrite evidence')
    else:output=Path(tempfile.mkdtemp(prefix=f'hivefs-stage{stage}-acceptance-',dir='/tmp'))
    start=time.monotonic();env=environment(args.sanitize)
    if stage==1:
        for name in ('HG_STAGE0_BINARY','HG_S12B_BINARY','HG_S14A_BINARY','HG_S14B_BINARY','HG_S15A_BINARY','HG_S16A_BINARY'):
            env.pop(name,None)
        env['HG_ACCEPTANCE_BASELINE_CACHE']=str(output/'accepted-baselines')
    selected=[s for s in suites if not args.suite or s[0] in args.suite]
    required=('bash','gcc','g++','make','mysql_config','pkg-config','timeout','rg','cmp','find')
    missing=[tool for tool in required if not shutil.which(tool,path=env.get('PATH'))]
    report=dict(schema_version=1,mode='asan-ubsan' if args.sanitize else 'normal',
                started_utc=datetime.datetime.now(datetime.timezone.utc).isoformat(),platform=platform.platform(),
                output_dir=str(output),scope='complete' if not args.suite else 'targeted',results=[],dependencies={},
                coverage_notes=[
                    'C assertion totals are not invented: C coverage is existing runner status plus PASS summaries.',
                    'EC regression uses a real portable liberasurecode RS backend via its existing ISA-L selection wrapper; native ISA-L qualification is not covered.',
                    ('Production configuration/refusal is tested; production runtime activation and Stage 1 functionality are intentionally not attempted.' if stage==0 else 'Stage 1 tests qualify only the private foundational namespace; no production or deferred-feature activation.'),
                    'Installed shared libraries are prebuilt; sanitizer instrumentation covers repository C test/guard code, not those libraries.'])
    report['stage']=stage;report['coverage_notes'].extend(notes)
    for package in ('raft','libuv','rocksdb'):
        if shutil.which('pkg-config'):
            v=subprocess.run(['pkg-config','--modversion',package],capture_output=True,text=True)
            report['dependencies'][package]=v.stdout.strip() if not v.returncode else 'unavailable: '+v.stderr.strip()
    print(f'Stage {stage} {report["mode"]}; evidence: {output}',flush=True)
    build_ok=False
    if missing:report['build']={'status':'failed','reason':'missing dependencies: '+', '.join(missing)}
    else:
        print('BUILD fresh normal guard (including all headers)',flush=True)
        path=output/'00-build.log'
        code,elapsed,reason=execute(['make','-B','-j4'],env,path,args.timeout)
        report['build']=dict(status='passed' if code==0 else 'failed',exit_code=code,duration_seconds=round(elapsed,3),log=str(path),reason=reason)
        report['build']['warnings']=re.findall(r'^.*warning:.*$',path.read_text(errors='replace'),re.M)
        build_ok=code==0
    report['permissions']=permissions()
    interrupted=report["build"].get("reason")=="interrupted"
    for index,(name,script,network) in enumerate(selected,1):
        reason=None
        if missing:reason=report['build']['reason']
        elif interrupted:reason='previous runner interrupted'
        elif not build_ok and name not in ('runner-reporting','command-codec','metadata-transactions','ec-placement-physical'):reason='guard build failed'
        elif network!='none' and not report['permissions'][network]:reason='required local sockets unavailable: '+str(report['permissions']['reasons'])
        if reason:
            result=skipped(name,reason);print(f'SKIP {name}: {reason}',flush=True)
        else:
            print(f'RUN {name}',flush=True)
            suite_env=env.copy()
            if stage==1:
                case_evidence=output/f'{index:02d}-{name}-case-evidence';case_evidence.mkdir(mode=0o700)
                suite_env['HG_ACCEPTANCE_CASE_EVIDENCE']=str(case_evidence)
            diagnostics=output/f'{index:02d}-{name}-sanitizers'
            if args.sanitize:
                diagnostics.mkdir(mode=0o700)
                suite_env['ASAN_OPTIONS']+=':log_path='+str(diagnostics/'asan')
                suite_env['UBSAN_OPTIONS']+=':log_path='+str(diagnostics/'ubsan')
            if name=='stage0-safeguards':suite_env['HG_RAFT_TEST_MODULE']=str(GUARD/'tests/test_stage0_safeguards.py')
            command=[sys.executable if script.endswith('.py') else 'bash',str(GUARD/'tests'/script)]
            path=output/f'{index:02d}-{name}.log'
            code,elapsed,reason=execute(command,suite_env,path,args.timeout)
            if args.sanitize:
                with path.open('a') as log:log.write(sanitizer_logs(diagnostics))
            result=suite_result(name,code,path.read_text(errors='replace'),elapsed,path,reason)
            interrupted=reason=='interrupted'
            print(f'{result["status"].upper()} {name} ({elapsed:.2f}s); {path}',flush=True)
        result['case_kind']='process' if network!='none' or name=='configuration' else 'unit/static'
        report['results'].append(result)
        report['totals']=totals(report['results'],build_ok,not args.suite and len(report['results'])==len(suites),acceptance_key)
        report['duration_seconds']=round(time.monotonic()-start,3)
        (output/'results.json').write_text(json.dumps(report,indent=2)+'\n')
    report['completed_utc']=datetime.datetime.now(datetime.timezone.utc).isoformat()
    report['duration_seconds']=round(time.monotonic()-start,3)
    (output/'results.json').write_text(json.dumps(report,indent=2)+'\n')
    total=report['totals'];lines=[f'Stage {stage} {report["mode"]}: '+('ACCEPTED' if total[acceptance_key] else 'NOT ACCEPTED (or targeted run)'),
        f'Suites executed={total["executed_suites"]} passed={total["passed_suites"]} failed={total["failed_suites"]} skipped={total["skipped_suites"]}',
        'Python cases: '+json.dumps(total['python_cases'],sort_keys=True),'Independent-process Python cases: '+json.dumps(total['process_cases'],sort_keys=True),f'C/static PASS summaries: {total["c_static_pass_summary_count"]}; runtime sanitizer diagnostics: {total["runtime_sanitizer_diagnostics"]}; suite warning lines: {total["build_warning_lines"]}; guard build warning lines: {len(report["build"].get("warnings",[]))}',f'Total execution seconds: {report["duration_seconds"]}',f'Evidence: {output}']
    for result in report['results']:
        if result['reason']:lines.append(f'{result["name"]}: {result["status"]}: {result["reason"]}')
    (output/'SUMMARY.txt').write_text('\n'.join(lines)+'\n');print('\n'.join(lines),flush=True)
    return 130 if interrupted else int(not build_ok or bool(total['failed_suites']) or bool(total['skipped_suites']) or bool(total['python_cases']['skipped']))

if __name__=='__main__':sys.exit(main())
