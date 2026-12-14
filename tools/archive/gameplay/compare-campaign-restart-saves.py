#!/usr/bin/env python3
"""Compare campaign progress and generation inputs around a retained original mission restart."""
import argparse
import hashlib
import json
from pathlib import Path
import shlex
import subprocess
import tempfile
from coverage_evidence import write_report

ROOT=Path(__file__).resolve().parents[1]
SOURCES=['tests/campaign-restart-save-compare.cpp','assets/packed_container.cpp','assets/save_loader.cpp',
         'assets/asset_file.cpp','assets/path_resolver.cpp','assets/persistence.hpp',
         'assets/persistence_internal.hpp','assets/asset_file.hpp','assets/path_resolver.hpp',
         'tools/compare-campaign-restart-saves.py']


def sha(path):return hashlib.sha256(path.read_bytes()).hexdigest()


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--saved',type=Path,required=True)
    p.add_argument('--restarted',type=Path,required=True)
    p.add_argument('--report',required=True)
    a=p.parse_args()
    parent=ROOT/'working/tests/campaign-restart-comparison';parent.mkdir(parents=True,exist_ok=True)
    out=Path(tempfile.mkdtemp(prefix='run-',dir=parent))
    sources={path:sha(ROOT/path) for path in SOURCES}
    report=dict(schema=1,success=False,sources=sources,scope=__doc__,output=str(out),
                saved=dict(path=str(a.saved.resolve()),sha256=sha(a.saved)),
                restarted=dict(path=str(a.restarted.resolve()),sha256=sha(a.restarted)))
    try:
        flags=shlex.split(subprocess.check_output(['pkg-config','--cflags','--libs','Qt6Core'],text=True))
        with (out/'build.log').open('w') as log:
            subprocess.run(['clang++','-std=c++17','-O2','-Wall','-Wextra','-Werror',
                            *[str(ROOT/path) for path in SOURCES[:5]],*flags,'-o',str(out/'compare')],
                           stdout=log,stderr=subprocess.STDOUT,check=True)
        result=subprocess.run([str(out/'compare'),str(a.saved.resolve()),str(a.restarted.resolve())],capture_output=True,text=True)
        report['comparison']=json.loads(result.stdout) if result.stdout else dict(error=result.stderr)
        if result.returncode:raise ValueError('Save comparison failed: '+str(report['comparison']))
        report['sources_stable']=all(sha(ROOT/path)==digest for path,digest in sources.items())
        if not report['sources_stable']:raise ValueError('Comparison sources changed')
        if sha(a.saved)!=report['saved']['sha256'] or sha(a.restarted)!=report['restarted']['sha256']:
            raise ValueError('Compared saves changed')
        report['success']=True
    except (OSError,ValueError,subprocess.SubprocessError) as error:
        report['error']=str(error)
    digest=write_report(ROOT,a.report,(json.dumps(report,indent=2)+'\n').encode())
    print(json.dumps(dict(success=report['success'],sha256=digest,error=report.get('error'))))
    return 0 if report['success'] else 1


if __name__=='__main__':raise SystemExit(main())
