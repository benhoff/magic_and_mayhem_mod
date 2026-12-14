#!/usr/bin/env python3
"""Export an inventory-based campaign ingredient checklist without changing a save."""
import argparse
import html
import json
from pathlib import Path
from campaign_ingredients import ROOT,catalog,inspect,sha
from coverage_evidence import write_report

def page(result):
    names=result['catalog']['names'];save=result['save'];owned=set(save['ingredient_ids'])
    parts=['<!doctype html><html lang="en"><meta charset="utf-8"><title>Ben campaign ingredients</title>',
           '<style>body{font:16px system-ui;max-width:1000px;margin:40px auto;padding:0 20px;color:#242526}table{border-collapse:collapse;width:100%}td,th{text-align:left;padding:10px;border-bottom:1px solid #ddd}.owned{color:#286329}.missing{color:#943b20}h2{margin-top:36px}</style>',
           '<h1>'+html.escape(Path(result['save_input']['path']).stem)+' — ingredient checklist</h1>',
           '<p>Current realm: '+html.escape(save['realm'])+'. '+str(len(owned))+' of 21 spell ingredients owned.</p>',
           '<p>Owned: '+html.escape(', '.join(names[i] for i in sorted(owned)))+'.</p>',
           '<p>Not yet owned: '+html.escape(', '.join(names[i] for i in range(21) if i not in owned))+'.</p>',
           '<p>Each map lists ingredients identified by its installed scripts. Ownership comes from this save’s current inventory; it does not establish where an item was collected or whether a map was completed. Historical map XP remains unknown.</p>']
    for realm in ('Celtic','Greek','Medieval'):
        parts.append('<h2>'+realm+'</h2><table><thead><tr><th>Map</th><th>Already owned</th><th>Not yet owned</th></tr></thead><tbody>')
        for row in result['catalog']['maps']:
            if row['realm']!=realm:continue
            yes=', '.join(names[i] for i in range(21) if row['mask']&(1<<i) and i in owned)
            no=', '.join(names[i] for i in range(21) if row['mask']&(1<<i) and i not in owned)
            if not row['known']:yes='Checklist unavailable'
            elif not row['mask']:yes='No ingredients listed'
            parts.append('<tr><td>'+html.escape(row['name'])+'</td><td class="owned">'+html.escape(yes)+'</td><td class="missing">'+html.escape(no)+'</td></tr>')
        parts.append('</tbody></table>')
    parts.append('<p>Save fingerprint: <code>'+result['save_input']['sha256']+'</code></p></html>')
    return '\n'.join(parts)+'\n'

def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--save',type=Path,required=True);p.add_argument('--game',type=Path,required=True)
    p.add_argument('--html',type=Path,required=True);p.add_argument('--report',required=True)
    a=p.parse_args();out=a.html.resolve()
    if not out.is_relative_to(ROOT/'working') or out.exists():p.error('Choose a new owned HTML output under working/')
    before=sha(a.save);saved,sources=inspect(a.save,ROOT/'working/build/campaign-ingredients')
    result=dict(schema=1,success=False,scope=__doc__,save_input=dict(path=str(a.save.resolve()),sha256=before),save=saved,catalog=catalog(a.game.resolve()),sources=sources,historical_xp_backfilled=False,save_modified=False)
    for name in ['tools/campaign_ingredients.py','tools/inspect-campaign-ingredients.py']:result['sources'][name]=sha(ROOT/name)
    result['sources_stable']=all(sha(ROOT/name)==digest for name,digest in result['sources'].items())
    result['inputs_stable']=sha(a.save)==before and all(sha(Path(name))==digest for name,digest in result['catalog']['inputs'].items())
    if not result['sources_stable'] or not result['inputs_stable']:raise ValueError('Inputs changed during read-only inspection')
    out.parent.mkdir(parents=True,exist_ok=True);out.write_text(page(result),encoding='utf-8')
    result.update(success=True,html=dict(path=str(out),sha256=sha(out)))
    digest=write_report(ROOT,a.report,(json.dumps(result,indent=2)+'\n').encode())
    print(json.dumps(dict(success=True,sha256=digest,owned=saved['ingredient_ids'],html=str(out))))
if __name__=='__main__':main()
