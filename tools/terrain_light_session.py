"""Opt-in normal-session lighting: fixed shared channel and owned native worker.

Graphics ownership and the original world scheduler are independent. Selecting
this backend never asserts equivalence for an unobserved map or a whole session.
"""
import contextlib,hashlib,importlib.util,json,mmap,os,secrets,shutil,signal,sqlite3,struct,subprocess,time
from pathlib import Path
ROOT=Path(__file__).resolve().parents[1]
HASH='40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168'
CAPACITY=8*1024*1024
SIZE=128+3*CAPACITY
DELTA_STATS_OFFSET=128+2*CAPACITY
DELTA_STATS=('request_bytes','reply_bytes','full_request_bytes','full_reply_bytes','seeds','resyncs')
SHADOW_ENV='MNM_LIGHT_PUBLICATION_SHADOW'
SHADOW_OFFSET=DELTA_STATS_OFFSET+64
SHADOW_JOURNAL=SHADOW_OFFSET+64+128*128*16
SHADOW_MAX_RECORDS=4096
SHADOW_ROW=struct.Struct('<13I')
SHADOW_FIELDS=('terrain_generation','tick','width','height','layers','worker_sequence',
               'lighting_generation','worker_tick','applied_sequence','outcome','publication_serial','phase','consumer')
SHADOW_RESULTS=('unavailable','other_tick','other_geometry','match','different',
                'dialogue_recovered','dialogue_match','dialogue_different')
DIALOGUE_LOG=SHADOW_JOURNAL+SHADOW_MAX_RECORDS*SHADOW_ROW.size+128*128*16
DIALOGUE_FIELDS=('worker_sequence','lighting_generation','tick','call_site','column','row','layer','outcome')
DIALOGUE_ROW=struct.Struct('<8I')
DIALOGUE_MAX_RECORDS=256
DIALOGUE_SITES=(0x5670b1,0x567533,0x56760b,0x567c7f)
DIALOGUE_OUTCOMES=('unavailable','applied','refused')
RAW=('MNM_LIGHT_DIR','MNM_LIGHT_MODE','MNM_LIGHT_LIMIT','MNM_LIGHT_ARM_RELOAD','MNM_LIGHT_SESSION_FILE')
STATS=['calls','applied','fallback','refused','disabled','processed','rejected','compared','mismatches','max_wait_ms','max_compute_us','last_caller','last_clock','last_changed','error','records','trace_active']
def sha(p):return hashlib.sha256(p.read_bytes()).hexdigest()
def load(name,path):
 spec=importlib.util.spec_from_file_location(name,ROOT/path);m=importlib.util.module_from_spec(spec);spec.loader.exec_module(m);return m

def selection(environment):
 value=environment.get('MNM_TERRAIN_LIGHTING','original')
 if value not in ('original','observe','native'):raise ValueError('MNM_TERRAIN_LIGHTING must be original, observe or native')
 capture=environment.get('MNM_TERRAIN_LIGHT_CAPTURE','none')
 if capture not in ('none','first32','reload32'):raise ValueError('MNM_TERRAIN_LIGHT_CAPTURE must be none, first32 or reload32')
 if value=='original' and capture!='none':raise ValueError('Lighting capture requires an admitted lighting session')
 delta=environment.get('MNM_TERRAIN_LIGHT_DELTA','0')
 if delta not in ('0','1') or (delta=='1' and (value!='native' or capture!='none')):
  raise ValueError('MNM_TERRAIN_LIGHT_DELTA=1 requires native lighting with capture disabled')
 shadow=environment.get(SHADOW_ENV,'0')
 if shadow not in ('0','1') or (shadow=='1' and delta!='1'):
  raise ValueError(f'{SHADOW_ENV}=1 requires V2 native lighting')
 return value,capture

def publication_observations(mapping):
 magic,count,dropped,dialogues,dialogues_dropped=struct.unpack_from('<4s32x2I4x2I',mapping,SHADOW_OFFSET)
 if magic!=b'LPS2' or count>SHADOW_MAX_RECORDS or dialogues>DIALOGUE_MAX_RECORDS:
  raise ValueError('Malformed lighting publication diagnostic')
 totals=dict.fromkeys(SHADOW_RESULTS,0)
 rows=[]
 for index in range(count):
  row=dict(zip(SHADOW_FIELDS,SHADOW_ROW.unpack_from(mapping,SHADOW_JOURNAL+index*SHADOW_ROW.size)))
  if row['outcome']>=len(SHADOW_RESULTS) or row['consumer'] not in (1,2):
   raise ValueError('Unknown lighting publication result or consumer')
  outcome=SHADOW_RESULTS[row['outcome']]
  row['outcome']=outcome
  row['consumer']='world' if row['consumer']==1 else 'minimap'
  totals[outcome]+=1
  rows.append(row)
 stamps=[]
 for index in range(dialogues):
  stamp=dict(zip(DIALOGUE_FIELDS,DIALOGUE_ROW.unpack_from(mapping,DIALOGUE_LOG+index*DIALOGUE_ROW.size)))
  if stamp['call_site'] not in DIALOGUE_SITES or stamp['outcome']>=len(DIALOGUE_OUTCOMES):
   raise ValueError('Unknown lighting dialogue result or call site')
  stamp['outcome']=DIALOGUE_OUTCOMES[stamp['outcome']]
  stamps.append(stamp)
 return dict(schema=2,count=count,dropped=dropped,totals=totals,acquisitions=rows,
             dialogue_stamps=stamps,dialogue_dropped=dialogues_dropped)

def stage(root,original,patched,environment):
 mode,capture=selection(environment)
 if mode=='original':return patched,{}
 if hashlib.sha256(original).hexdigest()!=HASH:raise ValueError('Unsupported lighting executable')
 if environment.get('MNM_MENU_DIRECTPLAY_DX6')!='1':raise ValueError('Lighting sessions require the admitted game-process wait boundary (MNM_MENU_DIRECTPLAY_DX6=1)')
 if any(k in environment for k in RAW):raise ValueError('Session lighting excludes legacy diagnostic channel overrides')
 game=root/'game';target=game/'MnmLight.dll'
 if game.is_symlink() or target.is_symlink() or not target.resolve().is_relative_to(game.resolve()):raise ValueError('Lighting DLL escapes disposable game')
 exporter=load('lighting_session_offsets','tools/export-menu-support.py');at=exporter.image_offset(original,0x4f27a0,8)
 if original[at:at+8]!=bytes.fromhex('568bf1e828000000'):raise ValueError('Lighting updater entry differs')
 dll,worker,build=load('lighting_session_build','tools/build-terrain-light-session.py').build(root/'lighting-build');shutil.copy2(dll,target)
 patched=load('lighting_session_import','tools/prepare-shadow-experiment.py').add_import(patched,'MnmLight.dll','LightAnchor',b'.mnlight')
 directory=root/'terrain-light-session';directory.mkdir(exist_ok=False);(directory/'.retain').write_text('Session lighting channel, bounded diagnostic corpus, native worker logs and SQLite outcome. Preserve.\n')
 channel=directory/'channel.bin';nonce=secrets.token_bytes(8)
 if not any(nonce):nonce=b'\1'+nonce[1:]
 protocol=2 if environment.get('MNM_TERRAIN_LIGHT_DELTA')=='1' else 1
 shadow=environment.get(SHADOW_ENV)=='1'
 if shadow:
  for site in DIALOGUE_SITES:
   at=exporter.image_offset(original,site,5)
   if original[at:at+5]!=b'\xe8'+struct.pack('<i',0x4f2140-site-5):
    raise ValueError('Dialogue lighting stamp call differs')
 header=bytearray(128);header[:8]=b'MNMLS002' if protocol==2 else b'MNMLS001';struct.pack_into('<3I',header,8,protocol,CAPACITY,7);header[36:44]=nonce;struct.pack_into('<2I',header,44,int(mode=='native'),{'none':0,'first32':1,'reload32':2}[capture])
 with channel.open('xb') as f:
  f.write(header);f.truncate(SIZE)
  if shadow:f.seek(SHADOW_OFFSET);f.write(b'LPS2')
 channel.chmod(0o600)
 return patched,dict(terrain_light_session=dict(schema=1,protocol=protocol,mode=mode,capture=capture,publication_shadow=shadow,channel=str(channel),nonce=nonce.hex(),dll_sha256=build['dll_sha256'],worker_sha256=build['worker_sha256'],sources=build['sources'],scope='Opt-in persistent native lighting with source-bound requests, original fallback latched after refusal/timeout, fixed storage and session-owned worker lifetime; no default rollout or whole-world scheduling claim.'))

def validate(root,metadata,environment,phase):
 root=root.resolve()
 if not root.is_relative_to(ROOT/'working'):raise ValueError('Lighting session must be owned below working/')
 policy=metadata.get('terrain_light_session')
 mode,capture=selection(environment)
 if policy is None:
  if mode!='original':raise ValueError('Lighting session was not staged')
  return None
 protocol=2 if environment.get('MNM_TERRAIN_LIGHT_DELTA')=='1' else 1
 if policy.get('schema')!=1 or policy.get('protocol',1)!=protocol or policy.get('mode')!=mode or policy.get('capture')!=capture or metadata.get('directplay_dx6') is None:raise ValueError('Lighting selection differs from staged policy')
 shadow=environment.get(SHADOW_ENV)=='1'
 if policy.get('publication_shadow',False)!=shadow or (
         shadow and not metadata.get('minimap_host_terrain',{}).get('shared_light')):
  raise ValueError('Lighting publication shadow requires staged shared World/minimap light')
 path=root/'terrain-light-session/channel.bin';worker=root/'lighting-build/mnm-terrain-light-session';dll=root/'game/MnmLight.dll'
 for p in (path,worker,dll):
  if p.is_symlink() or not p.resolve().is_relative_to(root) or not p.is_file():raise ValueError('Lighting resource path changed')
 if policy['channel']!=str(path) or path.stat().st_size!=SIZE or sha(worker)!=policy['worker_sha256'] or sha(dll)!=policy['dll_sha256']:raise ValueError('Lighting resource identity changed')
 for p,h in policy['sources'].items():
  source=(ROOT/p).resolve()
  if Path(p).is_absolute() or not source.is_relative_to(ROOT) or source.parts[len(ROOT.parts)] in ('working','original','.git') or sha(source)!=h:raise ValueError('Lighting build source changed: '+p)
 with path.open('rb') as f:
  header=f.read(128)
  if shadow:
   f.seek(SHADOW_OFFSET)
   if f.read(64)!=b'LPS2'+bytes(60):raise ValueError('Lighting publication shadow is stale')
  if protocol==2:
   f.seek(DELTA_STATS_OFFSET)
   if any(f.read(8*len(DELTA_STATS))):raise ValueError('Lighting delta statistics are stale')
 words=struct.unpack('<32I',header)
 expected_magic=b'MNMLS002' if protocol==2 else b'MNMLS001'
 if header[:8]!=expected_magic or words[2:5]!=(protocol,CAPACITY,phase) or header[36:44].hex()!=policy['nonce'] or words[11]!=int(mode=='native') or words[12]!={'none':0,'first32':1,'reload32':2}[capture] or words[13] or any(words[14:]):raise ValueError('Lighting channel is stale or incompatible')
 return policy

def authorize(root,metadata,environment):
 # The child receives only the source-checked staged channel, including after
 # the native-output bwrap boundary. Arbitrary inherited diagnostic paths vanish.
 for name in RAW:environment.pop(name,None)
 if validate(root,metadata,environment,0) is not None:environment['MNM_LIGHT_SESSION_FILE']='Z:'+str(root.resolve()/'terrain-light-session/channel.bin').replace('/','\\')

class Session:
 def __init__(self,root,metadata,environment):
  self.root=Path(root).resolve();self.metadata=metadata;self.environment=environment;self.child=None;self.mapping=None;self.log=None;self.failed=None;self.handlers={}
 def __enter__(self):
  self.policy=validate(self.root,self.metadata,self.environment,7)
  if self.policy is None:return self
  directory=self.root/'terrain-light-session';self.directory=directory
  try:
   with (directory/'channel.bin').open('r+b') as f:self.mapping=mmap.mmap(f.fileno(),SIZE)
   self.log=(directory/'worker.log').open('xb')
   for number in (signal.SIGTERM,signal.SIGINT):self.handlers[number]=signal.signal(number,self.interrupted)
   self.child=subprocess.Popen([str(self.root/'lighting-build/mnm-terrain-light-session'),'--session',str(directory/'channel.bin'),str(directory/'corpus.bin'),'--parent',str(os.getpid())],stdin=subprocess.DEVNULL,stdout=self.log,stderr=subprocess.STDOUT,close_fds=True,start_new_session=True)
   identity=Path('/proc',str(self.child.pid),'stat').read_text().rsplit(') ',1)[1].split()
   db=sqlite3.connect(directory/'outcome.sqlite3')
   with db:db.execute('CREATE TABLE IF NOT EXISTS lifecycle(pid INTEGER,start_ticks INTEGER,phase TEXT)');db.execute('INSERT INTO lifecycle VALUES (?,?,?)',(self.child.pid,int(identity[19]),'started'))
   db.close()
   deadline=time.monotonic()+3
   while time.monotonic()<deadline:
    if self.child.poll() is not None:raise RuntimeError('Lighting worker exited during startup')
    if struct.unpack_from('<I',self.mapping,16)[0]==0:return self
    time.sleep(.005)
   raise RuntimeError('Lighting worker startup timed out')
  except BaseException as e:self.failed=str(e);self.close();raise
 def interrupted(self,number,frame):
  raise SystemExit(128+number)
 def close(self):
  # A second cancellation must not interrupt reaping or the SQLite outcome.
  for number in self.handlers:signal.signal(number,signal.SIG_IGN)
  try:self._close()
  finally:
   for number,handler in self.handlers.items():signal.signal(number,handler)
   self.handlers.clear()
 def _close(self):
  if self.child is None:
   if self.mapping is not None:self.mapping.close();self.mapping=None
   if self.log is not None:self.log.close();self.log=None
   return
  early=self.child.poll() is not None
  if not early:
   os.killpg(self.child.pid,signal.SIGTERM)
   try:self.child.wait(timeout=3)
   except subprocess.TimeoutExpired:os.killpg(self.child.pid,signal.SIGKILL);self.child.wait(timeout=3)
  words=struct.unpack_from('<32I',self.mapping)
  protocol=self.policy.get('protocol',1)
  traffic=dict(zip(DELTA_STATS,struct.unpack_from('<6Q',self.mapping,DELTA_STATS_OFFSET))) if protocol==2 else {}
  shadow=publication_observations(self.mapping) if self.policy.get('publication_shadow') else None
  self.mapping.close();self.mapping=None;self.log.close()
  result=dict(schema=1,success=self.failed is None and not early and self.child.returncode==0 and not words[18] and not words[22] and not words[28],mode=self.policy['mode'],worker_exit=self.child.returncode,worker_exited_early=early,error=self.failed,statistics=dict(zip(STATS,words[14:31])),original_pixel_equivalence=False,complete_replacement=False,source_bound=True,scope=self.policy['scope'])
  if protocol==2:result.update(protocol=protocol,traffic=traffic)
  if shadow is not None:result['publication_shadow']=shadow
  db=sqlite3.connect(self.directory/'outcome.sqlite3')
  with db:db.execute('CREATE TABLE IF NOT EXISTS results(payload TEXT NOT NULL)');db.execute('INSERT INTO results VALUES (?)',(json.dumps(result,sort_keys=True),))
  db.close();self.result=result;self.child=None
 def __exit__(self,kind,error,tb):
  if error:self.failed=str(error)
  self.close()
  if kind is None and self.policy is not None and not self.result['success']:raise RuntimeError('Native lighting session ended with a refused/stopped worker; original lighting fallback was retained. See session SQLite outcome.')

@contextlib.contextmanager
def supervise(root,metadata,environment):
 with Session(root,metadata,environment) as session:yield session
