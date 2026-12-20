import json,os,re,shutil,subprocess,sys,glob
SDK='/home/user/lanes'; P=SDK+'/plugins/Coupler'; T='/tmp/sweep'
ids=sys.argv[1:] or sorted(os.listdir(T+'/plugins'))
def refs(path):
    s=set()
    try: t=open(path,encoding='utf-8',errors='replace').read()
    except FileNotFoundError: return s
    for m in re.finditer(r'Parameter (?:\{Increment:Base=)?(\d+)',t): s.add(int(m.group(1)))
    return s
def qrefs(path):
    s=set()
    try: d=json.load(open(path,encoding='utf-8'))
    except Exception: return s
    for e in d.get('Screen Mode Q-Links',{}).get('map',[]):
        for v in e.get('Q-Links',{}).values():
            if isinstance(v,int) and v>=0: s.add(v)
    return s
def setup(drive, plugdir=None, fav=None):
    D=drive+'/VST2 Plugins'; shutil.rmtree(drive,ignore_errors=True); os.makedirs(D)
    c=D+'/deltaphoenix78 - VST - Coupler'; shutil.copytree(P+'/build/deltaphoenix78 - VST - Coupler',c)
    os.makedirs(c+'/VST/native'); shutil.copy(P+'/build/native/coupler.so',c+'/VST/native/')
    j=json.load(open(c+'/plugin.json')); j['file-native']='VST/native/coupler.so'; json.dump(j,open(c+'/plugin.json','w'))
    if plugdir:
        dst=D+'/'+os.path.basename(plugdir); shutil.copytree(plugdir,dst)
        os.makedirs(dst+'/VST/native',exist_ok=True); shutil.copy(T+'/tool/stub.so',dst+'/VST/native/stub.so')
        j=json.load(open(dst+'/plugin.json')); j['file-native']='VST/native/stub.so'; j['kind']='instrument'; j.pop('category',None); json.dump(j,open(dst+'/plugin.json','w'))
        open(D+'/Coupler favorites.txt','w').write('seq 1 %s\n'%os.path.basename(plugdir))
    return c
# baseline
base=setup(T+'/drive/_base')
env=dict(os.environ,STUB_PARAMS='64'); env.pop('LANES_PLUGIN_ROOTS',None)
subprocess.run([T+'/tool/sweep',base+'/VST/native/coupler.so','None','/dev/null'],env=env,capture_output=True,timeout=120)
INV=re.compile(r'(?<![A-Za-z])Invalid(?![A-Za-z])')
baseInv=len(INV.findall(open(base+'/Plugin Skins/TUI.json').read()))
rows=[]
for id in ids:
    pd=glob.glob(T+'/plugins/%s/*'%id)[0]
    name=json.load(open(pd+'/plugin.json'))['name']
    used=refs(pd+'/Plugin Skins/TUI.json')|qrefs(pd+'/Plugin Skins/Q-Links.json')
    tabs=len(json.load(open(pd+'/Plugin Skins/TUI.json',encoding='utf-8'))['pageData'].get('tabs',[]))
    open(T+'/tool/used.txt','w').write(' '.join(map(str,sorted(used))))
    c=setup(T+'/drive/'+id,pd)
    env['STUB_PARAMS']=str(max(64,(max(used)+1) if used else 64))
    try:
        r=subprocess.run([T+'/tool/sweep',c+'/VST/native/coupler.so',name,T+'/tool/used.txt'],env=env,capture_output=True,text=True,timeout=180)
        res=[l for l in r.stdout.splitlines() if l.startswith('RESULT')] or ['RESULT crashed rc=%d %s'%(r.returncode,r.stderr[-200:])]
    except subprocess.TimeoutExpired: res=['RESULT timeout']
    merged=open(c+'/Plugin Skins/TUI.json').read()
    inv=len(INV.findall(merged))-baseInv-len(INV.findall(open(pd+'/Plugin Skins/TUI.json',encoding='utf-8',errors='replace').read()))
    v=subprocess.run(['python3',SDK+'/tools/validate.py',c],capture_output=True,text=True,cwd=SDK)
    vo=subprocess.run(['python3',SDK+'/tools/validate.py',pd],capture_output=True,text=True,cwd=SDK)
    errs=lambda out: set(l.split(':',1)[-1].strip()[:70] for l in out.splitlines() if l.startswith('ERROR') and 'TUI' in l)
    new=errs(v.stdout)-errs(vo.stdout)
    vl=((v.stdout.strip().splitlines() or ['?'])[-1])+(' NEW: '+' / '.join(new) if new else '')
    log=open(T+'/drive/%s/coupler.log'%id,'w'); log.write(r.stdout if 'r' in dir() else '')
    rows.append((id,name,len(used),max(used) if used else -1,tabs,res[0],inv,vl))
    print('|'.join(map(str,rows[-1])),flush=True)
