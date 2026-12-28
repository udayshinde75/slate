# Runs random queries in Slate and SQLite and reports any difference.
#
#   python3 scripts/checks/compare_queries.py build/release/tools/slate-cli WORKDIR SECONDS SEED
#
# WORKDIR must not exist yet; it is created, and left behind for inspection.
import sqlite3,subprocess,random,sys,os,shutil,time
cli,d,secs,seed=sys.argv[1],sys.argv[2],float(sys.argv[3]),int(sys.argv[4])
if os.path.exists(d): sys.exit(d+' already exists')
rng=random.Random(seed); shutil.rmtree(d,ignore_errors=True); os.makedirs(d)
lite=sqlite3.connect(':memory:'); setup=[]
T={'a':['id','g','v','s'],'b':['id','g','w','s'],'c':['id','k','v']}
setup+=["CREATE TABLE a (id INTEGER PRIMARY KEY, g INTEGER, v INTEGER, s VARCHAR(10))","CREATE TABLE b (id INTEGER, g INTEGER, w INTEGER, s VARCHAR(10))","CREATE TABLE c (id INTEGER, k INTEGER, v INTEGER)",
 "CREATE INDEX b_g ON b (g, w)","CREATE INDEX a_g ON a (g)","CREATE INDEX c_k ON c (k)","CREATE UNIQUE INDEX c_id ON c (id)"]
def lit(x): return 'NULL' if x is None else (f"'{x}'" if isinstance(x,str) else str(x))
def n(p=.12,lo=0,hi=9): return None if rng.random()<p else rng.randint(lo,hi)
W=['x','y','xy','','ab','Ab','zz']
for i in range(120): setup.append(f"INSERT INTO a VALUES ({i}, {lit(n())}, {lit(n(.1,-20,20))}, {lit(rng.choice(W+[None]))})")
for i in range(90): setup.append(f"INSERT INTO b VALUES ({i//2}, {lit(n())}, {lit(n(.1,-20,20))}, {lit(rng.choice(W+[None]))})")
for i in range(400): setup.append(f"INSERT INTO c VALUES ({i*3}, {lit(n(.05,0,60))}, {lit(n(.1,-5,5))})")
INT={'id','g','v','w','k'}
class Q:
    def __init__(s): s.k=0
    def alias(s): s.k+=1; return f't{s.k}'
q=None
def icol(sc):
    c=[f'{a}.{c}' for a,cs in sc for c in cs if c in INT]; return rng.choice(c)
def scol(sc):
    c=[f'{a}.{c}' for a,cs in sc for c in cs if c=='s']; return rng.choice(c) if c else None
def iexpr(sc,depth=2):
    r=rng.random()
    if depth==0 or r<.45: return icol(sc)
    if r<.6: return str(rng.randint(-10,40))
    if r<.75: return f"({iexpr(sc,depth-1)} {rng.choice('+-*')} {iexpr(sc,depth-1)})"
    if r<.8: return f"ABS({iexpr(sc,depth-1)})"
    if r<.86: return f"COALESCE({iexpr(sc,depth-1)}, {rng.randint(0,5)})"
    if r<.9 : return f"CASE WHEN {pred(sc,depth-1)} THEN {iexpr(sc,depth-1)} ELSE {iexpr(sc,depth-1)} END"
    if r<.93 and scol(sc): return f"LENGTH({scol(sc)})"
    if r<.96: return f"NULLIF({iexpr(sc,depth-1)}, {rng.randint(0,5)})"
    return '('+scalar(sc)+')'
def scalar(sc):
    t=rng.choice('abc'); a=q.alias(); inner=[(a,T[t])]
    w='' if rng.random()<.2 else ' WHERE '+pred(inner+(sc if rng.random()<.6 else []),1)
    return f"SELECT {rng.choice(['MAX','MIN','COUNT','SUM'])}({icol(inner)}) FROM {t} {a}{w}"
def pred(sc,depth=2):
    r=rng.random()
    if depth>0 and r<.28: return f"({pred(sc,depth-1)} {rng.choice(['AND','AND','OR'])} {pred(sc,depth-1)})"
    if depth>0 and r<.33: return f"(NOT {pred(sc,depth-1)})"
    if r<.38: return f"{icol(sc)} IS {rng.choice(['','NOT '])}NULL"
    if r<.45: x=rng.randint(-10,20); return f"{icol(sc)} {rng.choice(['','NOT '])}BETWEEN {x} AND {x+rng.randint(0,20)}"
    if r<.52: return f"{icol(sc)} {rng.choice(['','NOT '])}IN ({', '.join(lit(n(.1)) for _ in range(3))})"
    if depth>0 and r<.60:
        t=rng.choice('abc'); a=q.alias(); inner=[(a,T[t])]
        return f"{'NOT ' if rng.random()<.4 else ''}EXISTS (SELECT 1 FROM {t} {a} WHERE {pred(inner+sc,1)})"
    if depth>0 and r<.68:
        t=rng.choice('abc'); a=q.alias(); inner=[(a,T[t])]
        w='' if rng.random()<.3 else ' WHERE '+pred(inner+(sc if rng.random()<.5 else []),1)
        return f"{icol(sc)} {rng.choice(['','NOT '])}IN (SELECT {icol(inner)} FROM {t} {a}{w})"
    if r<.74 and scol(sc): return f"{scol(sc)} {rng.choice(['=','<','>=','<>'])} '{rng.choice(W)}'"
    if r<.90: return f"{icol(sc)} {rng.choice(['=','=','<','<=','>','>=','<>'])} {rng.randint(-10,40)}"
    return f"{iexpr(sc,min(depth,1))} {rng.choice(['=','<','<=','>','>=','<>'])} {iexpr(sc,min(depth,1))}"
def frm(depth):
    def one():
        r=rng.random()
        if depth>0 and r<.25:
            a=q.alias(); return f"({select(depth-1,['id','v'])}) {a}",[(a,['id','v'])]
        t=rng.choice('abc'); a=q.alias(); return f"{t} {a}",[(a,T[t])]
    text,sc=one()
    for _ in range(rng.choice([0,0,0,1,1,2])):
        t2,s2=one(); kind=rng.choice(['JOIN','LEFT JOIN','JOIN','LEFT JOIN','RIGHT JOIN','FULL JOIN'])
        both=sc+s2; on=f"{icol(sc)} = {icol(s2)}"
        if rng.random()<.3: on+=f" AND {pred(both,0)}"
        text+=f" {kind} {t2} ON {on}"; sc=both
    return text,sc
def select(depth,names=None):
    text,sc=frm(depth); w='' if rng.random()<.3 else ' WHERE '+pred(sc,2)
    cnt=len(names) if names else rng.randint(1,3)
    if rng.random()<.3:
        keys=[icol(sc) if rng.random()<.7 else iexpr(sc,1) for _ in range(rng.randint(0,2))]
        keys=[k for k in keys if '(SELECT' not in k and not k.lstrip('-').isdigit()]
        items=[]
        for i in range(cnt):
            if keys and rng.random()<.5: items.append(rng.choice(keys))
            else: items.append(rng.choice([f"COUNT(*)",f"SUM({icol(sc)})",f"MAX({iexpr(sc,1)})" ,f"MIN({icol(sc)})",f"COUNT(DISTINCT {icol(sc)})",f"SUM({icol(sc)}) + COUNT(*)"]))
        g=' GROUP BY '+', '.join(keys) if keys else ''
        h=f" HAVING COUNT(*) > {rng.randint(0,3)}" if rng.random()<.3 else ''
        dist=''
    else:
        items=[iexpr(sc,2) for _ in range(cnt)]; g=h=''; dist='DISTINCT ' if rng.random()<.2 else ''
    if names: items=[f"{e} AS {n_}" for e,n_ in zip(items,names)]
    return f"SELECT {dist}{', '.join(items)} FROM {text}{w}{g}{h}"
def query():
    global q; q=Q()
    r=rng.random()
    if r<.15:
        c=['id','v']; s=select(1,c); body=s
        for _ in range(rng.randint(1,2)): body+=f" {rng.choice(['UNION','UNION ALL','EXCEPT','INTERSECT'])} "+select(1,c)
        ints=body.count('INTERSECT')
        if ints and body.count(' UNION')+body.count(' EXCEPT'): return query()   # SQLite has no precedence here
        return body+(' ORDER BY 1, 2'+(f' LIMIT {rng.randint(1,20)}' if rng.random()<.5 else '') if rng.random()<.6 else '')
    if r<.22:
        return f"WITH x AS ({select(0,['id','v'])}), y (p, q) AS (SELECT id, v FROM x WHERE id > 3) SELECT x.id, y.q FROM x JOIN y ON x.id = y.p"
    s=select(1)
    if rng.random()<.35:
        m=s.count(',') and 1
        cols=1
        s+=' ORDER BY 1'+(' DESC' if rng.random()<.5 else '')
    return s
def norm(v):
    if v is None: return 'NULL'
    if isinstance(v,float): return str(int(v)) if v==int(v) else repr(v)
    return str(v)
for s in setup: lite.execute(s)
end=time.time()+secs; total=bad=errs=0; first=True; reasons={}
env=dict(os.environ)
def batch(qs,first):
    text=''.join(x+';\n' for x in (setup if first else []))+''.join(f"SELECT {900000+i} AS mark;\n{x};\n" for i,x in enumerate(qs))
    open(d+'/last.sql','w').write(text); p=subprocess.run([cli,d+'/d.slate'],input=text,capture_output=True,text=True,timeout=30)
    out=[None]*len(qs); cur=None; hdr=False; mark=False
    for line in p.stdout.split('\n'):
        while line.startswith('slate> ') or line.startswith('   ...> '): line=line[7 if line[0]=='s' else 8:]
        if line.startswith('| '):
            cells=[x.strip() for x in line[1:-1].split('|')]
            if cells==['mark']: mark=True; continue
            if mark: cur=int(cells[0])-900000; out[cur]=[]; hdr=True; mark=False; got=False; continue
            if cur is None: continue
            if not got: got=True; continue
            out[cur].append(tuple(cells))
        elif line.startswith('Error') and cur is not None: out[cur]=line
    return out,p
while time.time()<end:
    qs=[]; exp=[]
    while len(qs)<150:
        x=query()
        try: e=[tuple(norm(v) for v in r) for r in lite.execute(x).fetchmany(3000)]
        except sqlite3.Error as ex: continue
        if len(e)>=3000: continue
        qs.append(x); exp.append(e)
    got,p=batch(qs,first); first=False
    if p.returncode!=0: print('CLI EXIT',p.returncode,p.stderr[-300:]);
    for x,e,g in zip(qs,exp,got):
        total+=1
        if g is None: bad+=1; print('NO ANSWER',x[:700]); break
        if isinstance(g,str):
            errs+=1; k=g[:60]; reasons.setdefault(k,[0,x]); reasons[k][0]+=1; continue
        ordered=[c for c in x.split() if c=='ORDER']
        if sorted(e)!=sorted(g):
            bad+=1
            if bad<=6: print('DIFF',x[:900],'\n  sqlite',len(e),sorted(e)[:4],'\n  slate ',len(g),sorted(g)[:4])
        elif ordered and [r[0] for r in e]!=[r[0] for r in g]:
            bad+=1
            if bad<=6: print('ORDER DIFF',x[:900],'\n  sqlite',[r[0] for r in e][:8],'\n  slate ',[r[0] for r in g][:8])
print(f'seed {seed}: queries {total}, wrong {bad}, refused {errs}')
for k,(c,x) in sorted(reasons.items(),key=lambda t:-t[1][0])[:8]: print('  ',c,k,'\n       e.g.',x[:300])
