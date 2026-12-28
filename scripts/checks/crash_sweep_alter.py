# The same around ALTER TABLE: the table must be one of its committed versions.
#
#   python3 scripts/checks/crash_sweep_alter.py build/debug/tools/slate-cli WORKDIR COUNT
#
# WORKDIR must not exist yet; it is created, and left behind for inspection.
import subprocess,sys,os,shutil,signal,time,random,struct,concurrent.futures as cf
from collections import Counter
cli,d,n=sys.argv[1],sys.argv[2],int(sys.argv[3])
if os.path.exists(d): sys.exit(d+' already exists')
base=d+'/base'; shutil.rmtree(d,ignore_errors=True); os.makedirs(base)
R=range(300)
sql="CREATE TABLE t (id INTEGER PRIMARY KEY, x VARCHAR(40), v INTEGER);\nCREATE INDEX t_v ON t (v);\nINSERT INTO t VALUES "+", ".join(f"({i}, 'x{i}', {i%7})" for i in R)+";\n"
sql+="ALTER TABLE t ADD COLUMN c INTEGER NOT NULL DEFAULT 5;\nALTER TABLE t DROP COLUMN x;\nBEGIN;\nALTER TABLE t ADD COLUMN z INTEGER;\nUPDATE t SET v = 100;\nROLLBACK;\nALTER TABLE t RENAME COLUMN c TO cc;\nALTER TABLE t RENAME TO u;\nBEGIN;\nALTER TABLE u ADD COLUMN w INTEGER DEFAULT 1;\nDELETE FROM u;\nSELECT 424242 AS q;\n"
V=[[('id','x','v')]+[(str(i),f'x{i}',str(i%7)) for i in R],[('id','x','v','c')]+[(str(i),f'x{i}',str(i%7),'5') for i in R],[('id','v','c')]+[(str(i),str(i%7),'5') for i in R],[('id','v','cc')]+[(str(i),str(i%7),'5') for i in R]]
p=subprocess.Popen([cli,base+'/s.slate'],stdin=subprocess.PIPE,stdout=open(base+'/out','w'),stderr=subprocess.STDOUT,text=True)
p.stdin.write(sql); p.stdin.flush()
for _ in range(200):
    time.sleep(.05)
    if '424242' in open(base+'/out').read(): break
p.send_signal(signal.SIGKILL); p.wait()
errs=[l for l in open(base+'/out') if 'Error' in l]; assert not errs,errs
size=os.path.getsize(base+'/s.slate.wal'); rng=random.Random(5)
cuts=sorted(rng.sample(range(4096,size),n)+[size])   # anywhere, so mostly inside a record
def tables(o):
    res=[];cur=None
    for l in o.split('\n'):
        while l.startswith('slate> '): l=l[7:]
        if l.startswith('| '):
            c=tuple(x.strip() for x in l[1:-1].split('|')); cur=(cur or [])+[c]
        elif 'row(s)' in l or l.startswith('Error'): res.append(cur if 'row(s)' in l else l); cur=None
    return res
def one(c):
    w=f'{d}/c{c}'; os.makedirs(w)
    for f in('s.slate','s.slate.wal'): shutil.copy(f'{base}/{f}',w)
    os.truncate(w+'/s.slate.wal',c)
    q=''.join(f"SELECT * FROM {t} ORDER BY id;\nSELECT id FROM {t} ORDER BY id LIMIT 9999;\nSELECT v FROM {t} ORDER BY v;\nSELECT v FROM {t} ORDER BY v LIMIT 9999;\nINSERT INTO {t} (id) VALUES (900);\n" for t in 'tu')+"SELECT name FROM slate_tables WHERE name LIKE '%~%';\n"
    try: o=subprocess.run([cli,w+'/s.slate'],input=q,capture_output=True,text=True,timeout=40)
    except subprocess.TimeoutExpired: return c,'TIMEOUT'
    if o.returncode: return c,'EXIT '+str(o.returncode)+(o.stdout+o.stderr)[-200:]
    r=tables(o.stdout); shutil.rmtree(w)
    if len(r)!=11: return c,f'ANSWERS {len(r)} '+o.stdout[-200:].replace('\n',' / ')
    a,b=r[0:5],r[5:10]; live=[x for x in(a,b) if isinstance(x[0],list) or x[0] is None]
    if len(live)>1: return c,'BOTH NAMES EXIST'
    if r[10] and len(r[10])>1: return c,'LEFTOVER '+str(r[10])
    if not live: return c,'ok, no table yet'
    x=live[0]
    if x[0] is None or len(x[0])<2: return c,'ok, empty' if live[0] is a else 'EMPTY u'
    if x[0] not in V: return c,f'WRONG CONTENTS {len(x[0])} {x[0][:2]}'
    if x[1][1:]!=[(z[0],) for z in x[0][1:]]: return c,'ID INDEX'
    if x[2]!=x[3]: return c,'V INDEX'
    if live[0] is b and V.index(x[0])!=3: return c,'RENAMED TOO EARLY'
    return c,f'ok, version {V.index(x[0])}'+(' as u' if live[0] is b else '')
with cf.ThreadPoolExecutor(3) as ex: rs=list(ex.map(one,cuts))
print('wal',size,Counter(r[:40] for _,r in rs))
for c,r in [x for x in rs if not x[1].startswith('ok')][:8]: print(c,r[:300])
