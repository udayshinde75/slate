# Tries every order in which readers, writers and upgraders can take the steps of
# the reader-slot protocol in src/concurrency/lock_manager.cpp, which no test that
# relies on timing can do. It follows that code by hand: change both together.
#
#   python3 scripts/checks/lock_protocol.py
#
# A run is "ok" if a writer never holds the table beside anyone, somebody can
# always go on until all are done, and nothing is left behind. The last two runs
# leave out a step the protocol needs, and have to come out BROKEN.
def run(R,W,rounds,recheck=True,ownslot=True,U=0,once=True):
    # The first U readers go on to upgrade to X; a second upgrade at once is refused.
    # state: strong, slots, queue(tuple of (tid,mode,granted)), latch, procs(tuple of (pc,round))
    n=R+W
    start=(0,(0,)*2,(),-1,tuple(('idle',0) for _ in range(n)))
    seen={start}; st=[start]
    def compat(q,i):
        t,m,g=q[i]
        for k,(t2,m2,g2) in enumerate(q):
            if k!=i and (g2 or k<i) and (m=='X' or m2=='X'): return False
        return True
    def slot(t): return t%2 if ownslot else 0
    def step(s,t):
        strong,slots,q,latch,p=s; pc,r=p[t]
        def out(pc2,strong=strong,slots=slots,q=q,latch=latch,r=r):
            pp=list(p); pp[t]=(pc2,r); return (strong,slots,q,latch,tuple(pp))
        def setslot(v): l=list(slots); l[slot(t)]=v; return tuple(l)
        me=t+1
        if pc=='idle': return [] if r==rounds else [out('look' if t<R else 'latch')]
        if pc=='look': return [out('latch' if strong else 'cas')]
        if pc=='cas':
            if slots[slot(t)]: return [out('latch')]
            return [out('again' if recheck else 'inS',slots=setslot(me))]
        if pc=='again': return [out('undo' if strong else 'inS')]
        if pc=='undo':
            return [out('latch',slots=setslot(0))] if slots[slot(t)]==me else [out('inS')]
        if pc=='latch':
            if latch!=-1: return []
            return [out('flag' if t>=R else 'push',latch=t)]
        if pc=='flag': return [out('push' if (once and strong) else 'move0',strong=1)]
        if pc in('move0','move1'):
            i=int(pc[-1]); v=slots[i]; l=list(slots); l[i]=0
            return [out('move1' if i==0 else 'push',slots=tuple(l),q=(((v,'S',True),)+q) if v else q)]
        if pc=='push': return [out('wait',q=q+((me,'X' if t>=R else 'S',False),),latch=-1)]
        if pc=='wait':   # cv: runs whenever the predicate holds and the latch is free
            if latch!=-1: return []
            i=[k for k,e in enumerate(q) if e[0]==me][0]
            if not compat(q,i): return []
            l=list(q); l[i]=(me,l[i][1],True); l=tuple(l)
            return [out('inX' if q[i][1]=='X' else 'inQ',q=l,strong=int(any(e[1]=='X' for e in l)))]
        if t<U and pc in('inS','inQ'):      # LockTable + Acquire for the upgrade
            if latch!=-1: return []
            return [out('own',latch=t)]
        if pc=='own':
            if slots[slot(t)]==me: return [out('uflag',slots=setslot(0),q=((me,'S',True),)+q)]
            return [out('uflag')]
        if pc=='uflag': return [out('uerase' if (once and strong) else 'umove0',strong=1)]
        if pc in('umove0','umove1'):
            i=int(pc[-1]); v=slots[i]; l=list(slots); l[i]=0
            return [out('umove1' if i==0 else 'uerase',slots=tuple(l),q=(((v,'S',True),)+q) if v else q)]
        if pc=='uerase':
            if any(e[1]=='X' and not e[2] and e[0]<=U for e in q):   # someone is upgrading: refused, then released
                l=tuple(e for e in q if e[0]!=me); assert len(l)==len(q)-1
                return [out('idle',q=l,strong=int(any(e[1]=='X' for e in l)),latch=-1,r=r+1)]
            l=tuple(e for e in q if e[0]!=me); assert len(l)==len(q)-1,('upgrade lost its own lock',s)
            return [out('wait',q=((me,'X',False),)+l,latch=-1)]
        if pc=='inS':    # release: slot first
            if slots[slot(t)]==me: return [out('idle',slots=setslot(0),r=r+1)]
            return [out('inQ')]
        if pc in('inQ','inX'):
            if latch!=-1: return []
            l=tuple(e for e in q if e[0]!=me); assert len(l)==len(q)-1,('released a lock not in the queue',s)
            return [out('idle',q=l,strong=int(any(e[1]=='X' for e in l)),r=r+1)]
    while st:
        s=st.pop(); holders=[x[0] for x in s[4] if x[0] in('inS','inQ','inX')]
        if 'inX' in holders and len(holders)>1: return f'BROKEN: writer beside another holder after {len(seen)} states'
        nxt=[x for t in range(n) for x in step(s,t)]
        if not nxt:
            if any(x[1]!=rounds for x in s[4]): return f'STUCK: {s}'
            if s[0] or any(s[1]) or s[2]: return f'LEFT BEHIND: {s}'
        for x in nxt:
            if x not in seen: seen.add(x); st.append(x)
    return f'ok, {len(seen)} states'
for a in [(1,1,3),(2,2,1),(3,1,2),(2,2,2),(1,3,1)]:
    print(a,'|',run(*a),'| slots shared:',run(*a,ownslot=False))
for a in [(2,1,1),(2,1,2),(2,2,1)]:
    print(a,'with 1 upgrade |',run(*a,U=1),'| with 2 |',run(*a,U=2))
print('must be broken, moving readers every time:',run(2,2,1,once=False))
print('must be broken, no second look:',run(1,1,2,recheck=False))
