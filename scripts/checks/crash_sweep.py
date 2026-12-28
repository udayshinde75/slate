# Kills Slate mid-work, then recovers from its log cut at many points; every index
# must agree with its table. "torn" cuts inside index splits, "whole" elsewhere.
#
#   python3 scripts/checks/crash_sweep.py build/debug/tools/slate-cli WORKDIR COUNT whole|torn
#
# WORKDIR must not exist yet; it is created, and left behind for inspection.
from collections import Counter
import subprocess,sys,os,shutil,signal,time,random,concurrent.futures as cf
cli,d,n=sys.argv[1],sys.argv[2],int(sys.argv[3])
if os.path.exists(d): sys.exit(d+' already exists')
os.makedirs(d,exist_ok=True); base=d+'/base'; shutil.rmtree(base,ignore_errors=True); os.makedirs(base)
rng=random.Random(7); ids=list(range(1500)); rng.shuffle(ids)
def ins(v): return "INSERT INTO t VALUES "+", ".join(f"({i}, {i%3})" for i in v)+";\n"
sql="CREATE TABLE t (id INTEGER, v INTEGER);\nCREATE UNIQUE INDEX t_id ON t (id);\nCREATE INDEX t_v ON t (v);\n"
sql+=ins(ids[:700])+"DELETE FROM t WHERE id < 900;\n"+"BEGIN;\n"+ins(ids[700:1100])+"DELETE FROM t WHERE id > 1000;\nROLLBACK;\n"+ins(ids[700:900])+"BEGIN;\n"+ins(ids[1100:])+"UPDATE t SET v = 9 WHERE id < 700;\nCOMMIT;\nSELECT 424242 FROM t LIMIT 1;\n"
p=subprocess.Popen([cli,base+'/s.slate'],stdin=subprocess.PIPE,stdout=open(base+'/out','w'),stderr=subprocess.STDOUT,text=True)
p.stdin.write(sql); p.stdin.flush()
for _ in range(200):
    time.sleep(.05)
    if '424242' in open(base+'/out').read(): break
p.send_signal(signal.SIGKILL); p.wait()
size=os.path.getsize(base+'/s.slate.wal'); print('wal bytes',size)
import struct
wal=open(base+'/s.slate.wal','rb').read(); recs=[]; pos=None
for start in range(0,65536,4):   # header size is not needed: the first record stores its own offset
    if start+32<=len(wal):
        sz=struct.unpack_from('<I',wal,start)[0]
        if 66<=sz<=1<<22 and start>0 and any(struct.unpack_from('<Q',wal,start+o)[0]==start for o in (4,8)): pos=start;break
lo=next(o for o in (4,8) if struct.unpack_from('<Q',wal,pos+o)[0]==pos)
def rec(p):
    sz=struct.unpack_from('<I',wal,p)[0]; txn=struct.unpack_from('<Q',wal,p+lo+16)[0]; ty=struct.unpack_from('<H',wal,p+lo+24)[0]; return sz,txn,ty
while pos+32<=len(wal):
    sz,txn,ty=rec(pos); recs.append((pos,txn,ty)); pos+=sz
print('records',len(recs),Counter(t for _,_,t in recs))
# whole: the next record is neither a page image nor the catalog row that follows one
whole=[p for p,txn,ty in recs[len(recs)//50:] if ty!=22 and txn!=1]
torn=[p for p,txn,ty in recs[len(recs)//50:] if ty==22]
cuts=sorted(rng.sample(whole if sys.argv[4]=='whole' else torn,n)+[size])
Q="SELECT id FROM t ORDER BY id;\nSELECT id FROM t ORDER BY id LIMIT 99999;\nSELECT v FROM t ORDER BY v;\nSELECT v FROM t ORDER BY v LIMIT 99999;\n"
def parse(o):
    res=[];cur=None
    for l in o.splitlines():
        if 'row(s)' in l and cur is not None: res.append(cur);cur=None
        elif l.startswith('| '):
            c=l.strip('| ').strip()
            if c in('id','v'): cur=[]
            elif cur is not None: cur.append(c)
    return res
def one(c):
    w=f'{d}/c{c}'; shutil.rmtree(w,ignore_errors=True); os.makedirs(w)
    for f in('s.slate','s.slate.wal'): shutil.copy(f'{base}/{f}',w)
    os.truncate(w+'/s.slate.wal',c)
    try: o=subprocess.run([cli,w+'/s.slate'],input=Q,capture_output=True,text=True,timeout=30); o=o.stdout+o.stderr
    except subprocess.TimeoutExpired: return c,'TIMEOUT'
    shutil.rmtree(w)
    if "no such table" in o.lower() or "does not exist" in o.lower() or "unknown table" in o.lower(): return c,'no table yet'
    r=parse(o)
    if len(r)!=4: return c,'ERROR '+o[-250:].replace('\n',' / ')
    if r[0]!=r[1] : return c,f'ID INDEX DIFFERS heap={len(r[0])} index={len(r[1])}'
    if r[2]!=r[3] : return c,f'V INDEX DIFFERS heap={len(r[2])} index={len(r[3])}'
    return c,f'ok'
with cf.ThreadPoolExecutor(4) as ex: rs=list(ex.map(one,cuts))
from collections import Counter
print(Counter(r.split(' heap')[0][:60] for _,r in rs))
for c,r in [x for x in rs if x[1] not in('ok','no table yet')][:12]: print(c,r)
