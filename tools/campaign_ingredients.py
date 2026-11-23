"""Current-inventory checklists from installed map scripts, never historical XP."""
import configparser
import hashlib
import json
from pathlib import Path
import re
import shlex
import struct
import subprocess

ROOT=Path(__file__).resolve().parents[1]
REALMS=('Celtic','Greek','Medieval')
ARTEFACT_KEYS={'deployedartefact','charactersartefact','dependentartefact','speechartefact',*[f'artefact{i}' for i in range(1,11)]}
INSPECT_SOURCES=['tools/inspect-campaign-ingredients.cpp','assets/packed_container.cpp','assets/save_loader.cpp','assets/asset_file.cpp','assets/path_resolver.cpp']

def sha(path):
    with Path(path).open('rb') as f:return hashlib.file_digest(f,'sha256').hexdigest()

def config(path):
    # The installed scripts contain literal percentages and free-form comments.
    p=configparser.ConfigParser(strict=False,interpolation=None,inline_comment_prefixes=(';',))
    p.read_string(Path(path).read_text(encoding='cp1252'));return p

def script_mask(script):
    mask=0
    for section in script.sections():
        if not re.fullmatch(r'EVENT_(?:[1-9][0-9]{0,2})',section,re.I):continue
        if not 1<=int(section[6:])<=512:continue
        row=script[section]
        if row.get('valid','false').casefold() not in ('true','1'):continue
        for key,value in row.items():
            try:number=int(value)
            except ValueError:continue
            if key=='itemgained' and 0<=number<21:mask|=1<<number
            elif key in ARTEFACT_KEYS and 97<=number<118:mask|=1<<(number-97)
    return mask

def safe_asset(root,name):
    p=Path(str(name).replace('\\','/'))
    if p.is_absolute() or '..' in p.parts or ':' in str(p):raise ValueError('Invalid map asset path')
    q=(root/p).resolve()
    if not q.is_relative_to(root.resolve()):raise ValueError('Map asset escapes installation')
    return q

def catalog(game):
    game=Path(game);sources={};rows=[]
    names_path=game/'CFG/mitt.cfg';names=config(names_path)['STRINGS'];sources[str(names_path)]=sha(names_path)
    labels=[names.get(f'str_{i:02}',f'Ingredient {i}') for i in range(21)]
    for realm in REALMS:
        path=game/f'Realms/{realm}/{realm}.cfg';source=config(path);sources[str(path)]=sha(path)
        for region in range(1,20):
            script_path=game/f'Realms/{realm}/{realm}Script{region}.CFG';section=f'REGION{region}'
            if section not in source:continue
            row=source[section];known=script_path.is_file();mask=0
            if not re.fullmatch('[A-Za-z0-9_]{1,32}',row.get('sectionprefix','')):raise ValueError('Invalid section prefix')
            if known:mask=script_mask(config(script_path));sources[str(script_path)]=sha(script_path)
            # Independent placement cross-check: every static ingredient in the
            # selected specific/random sections must also be listed by script.
            placement_mask=0;placement_files=[]
            numbers={int(n) for n in re.findall(r'\(\s*(\d+)\s*,',row.get('specific',''))}
            numbers|={int(n) for n in re.findall(r'(\d+)_\d+',row.get('random',''))}
            for number in sorted(numbers):
                file=safe_asset(game,row.get('path',''))/f"{row.get('sectionprefix','')}{number:02}.mps"
                data=file.read_bytes();sources[str(file)]=sha(file);placement_files.append(str(file))
                if len(data)<16 or data[:4]!=b'MPS\0' or struct.unpack_from('<I',data,8)[0]!=1 or len(data)!=16+40*struct.unpack_from('<I',data,12)[0]:raise ValueError('Invalid MPS placement file: '+str(file))
                for record in struct.iter_unpack('<10i',data[16:]):
                    if record[3]==5 and 97<=record[4]<118:placement_mask|=1<<(record[4]-97)
            if placement_mask&~mask:raise ValueError('Script checklist misses placed ingredients: '+realm+'/'+str(region))
            rows.append(dict(realm=realm,region=region,name=row.get('name',f'Region {region}'),known=known,mask=mask,placement_mask=placement_mask,script=str(script_path),placements=placement_files))
    return dict(names=labels,maps=rows,inputs=sources,scope='Listed script ingredients, cross-checked against selected installed MPS placements. Current ownership, not historical pickup/completion or exhaustive custom-script semantics.')

def inspect(save,build):
    build=Path(build);build.mkdir(parents=True,exist_ok=True)
    inputs=INSPECT_SOURCES+['assets/persistence.hpp','assets/persistence_internal.hpp','assets/asset_file.hpp','assets/path_resolver.hpp']
    fingerprints={p:sha(ROOT/p) for p in inputs};manifest=build/'inputs.json';binary=build/'inspect-campaign-ingredients'
    if not binary.exists() or not manifest.exists() or json.loads(manifest.read_bytes())!=fingerprints:
        flags=shlex.split(subprocess.check_output(['pkg-config','--cflags','--libs','Qt6Core'],text=True))
        with (build/'build.log').open('w') as log:
            subprocess.run(['clang++','-std=c++17','-O2','-Wall','-Wextra','-Werror',*[str(ROOT/p) for p in INSPECT_SOURCES],*flags,'-o',str(binary)],stdout=log,stderr=subprocess.STDOUT,check=True)
        manifest.write_text(json.dumps(fingerprints,sort_keys=True)+'\n')
    result=json.loads(subprocess.check_output([str(binary),str(Path(save).resolve())],text=True));return result,fingerprints
