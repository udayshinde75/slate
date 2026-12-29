# Works out random DECIMAL expressions in Slate and with Python's decimal, and
# reports where they disagree.
#
#   python3 scripts/checks/compare_decimals.py build/release/tools/slate-cli WORKDIR COUNT SEED
#
# WORKDIR must not exist yet; it is created, and left behind for inspection.
import os,random,subprocess,sys
from decimal import *
getcontext().prec=200
cli,d,n,seed=sys.argv[1],sys.argv[2],int(sys.argv[3]),int(sys.argv[4])
if os.path.exists(d): sys.exit(d+' already exists')
os.makedirs(d); db=d+'/d.slate'
R=random.Random(seed)
def num():
    d=R.choice([1,2,3,5,9,17,18,19,20,30,37,38]); s=R.randint(0,d)
    v=R.choice([10**d-1,10**(d-1),R.randrange(10**d),R.randrange(10**d)])
    return Decimal(v).scaleb(-s)*R.choice([1,-1])
def lit(x):
    t=format(x,'f')
    if '.' not in t: t+='.0' if len(t.strip('-').lstrip('0'))<38 else ''
    return f'({t})'
def fit(x):   # the documented rule: drop digits after the point until 38 fit
    s=max(0,-x.as_tuple().exponent)
    s=min(s,38)
    while True:
        r=x.quantize(Decimal(1).scaleb(-s),ROUND_HALF_UP)
        if abs(int(r.scaleb(s)))<10**38: return r
        if s==0: return None
        s-=1
qs=[];want=[]
for _ in range(n):
    a,b=num(),num(); op=R.choice('+-*/%<=r')
    A,B=lit(a),lit(b)
    if op in '+-*': 
        r=fit(eval(f'a{op}b')); qs.append(f'SELECT {A}{op}{B};'); want.append(('v',r))
    elif op=='/': qs.append(f'SELECT {A}/{B};'); want.append(('d',None if b==0 else a/b, b==0))
    elif op=='%': qs.append(f'SELECT {A}%{B};'); want.append(('v',None if b==0 else a%b))
    elif op=='r':
        k=R.randint(-5,12); q=a if k>=-a.as_tuple().exponent else a.quantize(Decimal(1).scaleb(-k),ROUND_HALF_UP)
        if abs(q)>=Decimal(10)**38:q=None
        qs.append(f'SELECT ROUND({A},{k});'); want.append(('v',q))
    else: qs.append(f'SELECT CASE WHEN {A}{op}{B} THEN 1 ELSE 0 END;'); want.append(('v',Decimal(int(a<b if op=="<" else a==b))))
out=subprocess.run([cli,db],input='\n'.join(q+"\nSELECT 'zz';" for q in qs)+'\n',capture_output=True,text=True)
t=out.stdout
import re
parts=re.split(r'zz',t); bad=0;errs=0
def value(p):
    for l in p.split('\n'):
        l=l.strip(' |')
        if re.fullmatch(r'-?\d+(\.\d+)?',l): return Decimal(l)
for q,w,p in zip(qs,want,parts):
    g=value(p)
    if w[0]=='v': ok=(g==w[1]) if w[1] is not None else g is None
    else:
        if w[2]: ok=g is None
        elif g is None: ok=abs(w[1])>=Decimal(10)**38-1
        else:
            # 17 significant digits, or 38 places where the number is too small for that
            ok=abs(g-w[1])<=max(abs(w[1])*Decimal('0.5e-16'),Decimal('0.5e-38'))
    errs+=g is None
    if not ok: bad+=1; print('BAD',q,'want',w[1],'got',g) if bad<8 else None
print('seed',seed,'checked',len(want),'parts',len(parts)-1,'errors',errs,'bad',bad)
sys.exit(1 if bad else 0)
