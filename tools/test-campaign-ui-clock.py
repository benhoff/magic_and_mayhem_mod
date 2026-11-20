#!/usr/bin/env python3
"""Bind the native preview to fresh ABI execution and exact retained map observations."""
import argparse
import hashlib
import importlib.util
import json
from pathlib import Path
import subprocess
import tempfile
from coverage_evidence import Reader, write_report

ROOT=Path(__file__).resolve().parents[1]


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--prefix',type=Path,required=True)
    for key in ['before','after','before-clock','after-clock','report']:
        p.add_argument('--'+key,required=True)
    a=p.parse_args()
    spec=importlib.util.spec_from_file_location('ui_claims',ROOT/'tools/draft-coverage-claims.py')
    module=importlib.util.module_from_spec(spec);spec.loader.exec_module(module)
    register=json.loads((ROOT/'research/runtime/coverage/register.json').read_text())
    declaration=module.declaration(ROOT,register,['NP.campaign-ui-cadence'],['native.campaign-ui-cadence-20261120'])
    parent=ROOT/'working/tests/campaign-ui-clock';parent.mkdir(parents=True,exist_ok=True)
    out=Path(tempfile.mkdtemp(prefix='run-',dir=parent))
    stem=str(Path(a.report).with_suffix(''))
    abi=stem+'-abi.json';comparison=stem+'-comparison.json'
    report=dict(schema=1,success=False,kind='native_campaign_map_bound_acceptance',
                claims=declaration['claims'],sources=declaration['sources'],
                scope='Fresh PE32 ABI/policy execution plus fresh analysis of exact retained current-source Ben.sav map captures. This does not recollect a live game or accept either failed encompassing storage journey. Native bounded preview only; no original equivalence, dialogs, arbitrary saves/input or normal Quit.')
    try:
        with (out/'checks.log').open('w') as log:
            subprocess.run(['python3',str(ROOT/'tools/test-campaign-ui-entry.py'),'--prefix',str(a.prefix),'--report',abi],cwd=ROOT,stdout=log,stderr=subprocess.STDOUT,check=True,timeout=90)
            subprocess.run(['python3',str(ROOT/'tools/analyze-campaign-ui-clock.py'),'--before',a.before,'--after',a.after,'--before-clock',a.before_clock,'--after-clock',a.after_clock,'--report',comparison],cwd=ROOT,stdout=log,stderr=subprocess.STDOUT,check=True,timeout=30)
        with Reader(ROOT) as reader:
            witnesses={name:reader.json(name) for name in [abi,comparison]}
            report['witnesses']={name:reader.digest(name) for name in witnesses}
            coverage={}
            for name,witness in witnesses.items():
                if not witness['success']:raise ValueError('Failed witness: '+name)
                for path,digest in witness['sources'].items():
                    if path in declaration['sources']:
                        if declaration['sources'][path]!=digest:raise ValueError('Witness source differs: '+path)
                        coverage[path]=name
            # Keep the live collector's complete compiled/backend provenance,
            # not just the six files that implement this native policy.
            live=reader.json(a.after)['collector_report']
            if not live['sources_unchanged']:raise ValueError('Live witness source instability')
            report['live_witness']=dict(record=a.after,sha256=reader.digest(a.after))
            for path,digest in live['sources'].items():
                if path in declaration['sources']:
                    if declaration['sources'][path]!=digest:raise ValueError('Live source differs: '+path)
                    coverage[path]=a.after
            own=str(Path(__file__).relative_to(ROOT));coverage[own]='this fresh acceptance process'
            for path in ['tools/draft-coverage-claims.py','tools/coverage_claims.py','tools/coverage_evidence.py']:
                coverage[path]='imported and exercised by this fresh acceptance process'
            if set(coverage)!=set(declaration['sources']):
                raise ValueError('Missing execution source witnesses: '+str(set(declaration['sources'])-set(coverage)))
            report['source_witnesses']=coverage
            report['display_fps']=witnesses[comparison]['after']['display_fps']
        report['sources_unchanged']=all(hashlib.sha256((ROOT/path).read_bytes()).hexdigest()==digest for path,digest in declaration['sources'].items())
        if not report['sources_unchanged']:raise ValueError('Declared sources changed during acceptance')
        report['success']=True
    except (OSError,ValueError,subprocess.SubprocessError) as error:
        report['error']=str(error)
    digest=write_report(ROOT,a.report,(json.dumps(report,indent=2)+'\n').encode())
    print(json.dumps(dict(success=report['success'],sha256=digest,output=str(out),error=report.get('error'))))
    return 0 if report['success'] else 1


if __name__=='__main__':raise SystemExit(main())
