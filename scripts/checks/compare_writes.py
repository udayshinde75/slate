# Runs random changes, rollbacks, reopens and ALTER TABLE in Slate and SQLite and
# reports the first statement after which they differ.
#
#   python3 scripts/checks/compare_writes.py build/release/tools/slate-cli WORKDIR SECONDS SEED
#
# WORKDIR must not exist yet; it is created, and left behind for inspection.
import sqlite3,subprocess,random,sys,os,shutil,time
cli,d,secs,seed=sys.argv[1],sys.argv[2],float(sys.argv[3]),int(sys.argv[4])
if os.path.exists(d): sys.exit(d+' already exists')
rng=random.Random(seed); end=time.time()+secs; rounds=stmts=bad=refused=0
def lit(x): return 'NULL' if x is None else (f"'{x}'" if isinstance(x,str) else str(x))
def val(p=.1,lo=-20,hi=60): return None if rng.random()<p else rng.randint(lo,hi)
def text(): return None if rng.random()<.1 else rng.choice(['a','b','cc','é'])*rng.choice([1,2,30,200])
def where():
    r=rng.random()
    if r<.35: return f"id = {rng.randint(0,400)}"
    if r<.55: x=rng.randint(0,380); return f"id >= {x} AND id < {x+rng.randint(1,40)}"
    if r<.7: return f"v = {rng.randint(-20,60)}"
    if r<.8: return f"v IS NULL"
    if r<.9: return f"u BETWEEN {rng.randint(-20,30)} AND {rng.randint(0,60)}"
    return f"id IN (SELECT id + 1 FROM t WHERE v < {rng.randint(-20,40)})"
alters=0
def stmt():
    global alters
    if rng.random()<.03:
        alters+=1; xs=[c[1] for c in lite.execute('PRAGMA table_info(t)') if c[1].startswith('x')]
        if xs and rng.random()<.6:
            c=rng.choice(xs); return rng.choice([f'ALTER TABLE t DROP COLUMN {c}',f'ALTER TABLE t RENAME COLUMN {c} TO x{alters}',f'UPDATE t SET {c} = NULL WHERE v > 5' if rng.random()<.5 else f'UPDATE t SET {c} = {c} WHERE v > 5'])
        return f"ALTER TABLE t ADD COLUMN x{alters} "+rng.choice(['INTEGER','INTEGER DEFAULT 42',"VARCHAR(9) NOT NULL DEFAULT 'xy'"])
    r=rng.random()
    if r<.42:
        rows=[f"({rng.randint(0,400)}, {lit(val())}, {lit(val(.4,0,3000))}, {lit(text())}, {rng.randint(0,9)})" for _ in range(rng.choice([1,1,1,3,12]))]
        return "INSERT INTO t (id, v, u, s, d) VALUES "+", ".join(rows)
    if r<.47: return f"INSERT INTO t (id, v) SELECT id + {rng.randint(100,500)}, v FROM t WHERE {where()}"
    if r<.5: return f"INSERT INTO t (id) VALUES ({rng.randint(0,400)})"
    if r<.75:
        c=rng.choice(["v = v + 1","v = NULL",f"v = {val(0)}",f"s = {lit(text())}",f"u = {rng.randint(0,3000)}","u = u + 1",f"id = id + {rng.choice([1,1000])}",f"s = s || 'z', v = id","id = 0 - id"])
        return f"UPDATE t SET {c} WHERE {where()}"
    if r<.87: return f"DELETE FROM t WHERE {where()}"
    return rng.choice(['BEGIN','COMMIT','ROLLBACK'])
CHK=["SELECT * FROM t ORDER BY id","SELECT id, v, u, LENGTH(s), SUBSTR(s, 1, 2), d FROM t ORDER BY id","SELECT id FROM t ORDER BY id LIMIT 99999","SELECT v FROM t ORDER BY v LIMIT 99999","SELECT v FROM t ORDER BY v","SELECT u FROM t WHERE u IS NOT NULL ORDER BY u","SELECT u FROM t WHERE u > -1 ORDER BY u LIMIT 99999","SELECT COUNT(*), SUM(v) FROM t"]
SETUP=["CREATE TABLE t (id INTEGER PRIMARY KEY NOT NULL, v INTEGER, u INTEGER UNIQUE, s VARCHAR(500) DEFAULT 'dflt', d INTEGER DEFAULT 7)","CREATE INDEX t_v ON t (v)"]
def run(sqls,reopen):
    out=[]
    for part in reopen:
        t=''.join(f"SELECT {900000+i} AS mark;\n{x};\n" for i,x in part)
        p=subprocess.run([cli,d+'/d.slate'],input=t,capture_output=True,text=True,timeout=60)
        if p.returncode: print('EXIT',p.returncode,p.stderr[-300:]); out.append(('exit',p.returncode))
        out.append(p.stdout)
    return out
def parse(o,res):
    cur=None; mark=got=False
    for line in o.split('\n'):
        while line.startswith('slate> ') or line.startswith('   ...> '): line=line[7 if line[0]=='s' else 8:]
        if line.startswith('| '):
            c=tuple(x.strip() for x in line[1:-1].split('|'))
            if c==('mark',): mark=True; continue
            if mark: cur=int(c[0])-900000; res[cur]=[]; mark=got=False; continue
            if not got: got=True; continue
            res[cur].append(c)
        elif line.startswith('Error') and cur is not None: res[cur]=line
def shrink(parts,k):
    # replay everything up to k with a check after each statement; name the first that diverges
    global d
    keep=d; d=keep+'-replay'; shutil.rmtree(d,ignore_errors=True); os.makedirs(d)
    lite=sqlite3.connect(':memory:',isolation_level=None); n=0; ps=[]; want={}; sql={}
    for p in parts:
        q=[]
        for j,x in p:
            if j>k or x in CHK: continue
            try: lite.execute(x); want[n]='ok'
            except sqlite3.Error as e: want[n]='err '+str(e)
            sql[n]=x; q.append((n,x)); n+=1
            want[n]=[tuple('NULL' if v is None else str(v) for v in r) for r in lite.execute(CHK[0]).fetchall()]
            sql[n]=CHK[0]; q.append((n,CHK[0])); n+=1
        ps.append(q)
    res={}
    for o in run(None,ps):
        if not isinstance(o,tuple): parse(o,res)
    for j in range(n):
        g=res.get(j,'MISSING'); e=want[j]
        same=(g==e) if isinstance(e,list) else (isinstance(g,str)==e.startswith('err'))
        if not same:
            print('--- first divergence, last statements:')
            for m in range(j+1):
                if sql[m].startswith(('ALTER','BEGIN','COMMIT','ROLLB')): print('      hist',sql[m],'|',str(want[m])[:60],'|',str(res.get(m))[:80])
            for m in range(max(0,j-9),j+1):
                if sql[m]!=CHK[0]: print('   ',sql[m][:260],'| lite:',str(want[m])[:80],'| slate:',str(res.get(m))[:120])
            if isinstance(e,list) and isinstance(g,list): a=set(e); b=set(g) if isinstance(g,list) else g; print('    only lite',list(a-set(b))[:5],'only slate',list(set(b)-a)[:5])
            break
    else: print('--- replay with checks in between did not diverge')
    d=keep
while time.time()<end:
    rounds+=1; shutil.rmtree(d,ignore_errors=True); os.makedirs(d)
    lite=sqlite3.connect(':memory:',isolation_level=None); intx=False; plan=[]; exp={}; parts=[[]]
    sqls=SETUP[:]
    i=0
    for x in (sqls[n] if n<len(sqls) else stmt() for n in range(220)):
        if x=='BEGIN':
            if intx: continue
            intx=True
        elif x in('COMMIT','ROLLBACK'):
            if not intx: continue
            intx=False
        x2=x
        try:
            # SQLite's UPDATE checks unique keys row by row; Slate's checks the whole statement, as the standard says
            n=lite.execute(x2).rowcount; exp[i]='ok'
        except sqlite3.Error as e:
            exp[i]='err'
            if x.startswith('UPDATE') and ('id + ' in x or 'u + ' in x or '0 - id' in x): exp[i]='skip'
        if exp[i]=='skip':   # not comparable: leave it out
            continue
        parts[-1].append((i,x)); i+=1; stmts+=1
        if rng.random()<.12:
            for c in CHK:
                exp[i]=[tuple('NULL' if v is None else str(v) for v in r) for r in lite.execute(c).fetchall()]; parts[-1].append((i,c)); i+=1
            if not intx and rng.random()<.4: parts.append([])
    if intx: lite.execute('ROLLBACK')
    parts.append([])   # closing with a transaction open must undo it
    for c in CHK: exp[i]=[tuple('NULL' if v is None else str(v) for v in r) for r in lite.execute(c).fetchall()]; parts[-1].append((i,c)); i+=1
    res={}
    for o in run(None,parts):
        if isinstance(o,tuple): bad+=1; continue
        parse(o,res)
    lookup={k:v for p in parts for k,v in p}
    for k in range(i):
        g=res.get(k,'MISSING'); e=exp[k]
        if e=='ok': ok=not isinstance(g,str)
        elif e=='err': ok=isinstance(g,str) and g.startswith('Error'); refused+=1
        else: ok=g==e
        if not ok:
            shrink(parts,k); bad+=1; print('DIFF round',rounds,lookup[k][:300],'\n expected',str(e)[:300],'\n got',str(g)[:300]); break
    if bad>3: break
print(f'seed {seed}: rounds {rounds}, statements {stmts}, refused by both {refused}, wrong {bad}')
