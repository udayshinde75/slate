# Tries every order in which threads can take the steps of reading a page without
# a pin or a latch (src/buffer/read_marks.h, Frame::readable_as), which no test
# that relies on timing can do. It follows that code by hand: change both together.
#
#   python3 scripts/checks/unpinned_read_protocol.py
#
# There is one frame. Page 1 is in it at first, and an evictor may put page 2 there
# and bring page 1 back. A run is "ok" if nobody reads the frame while it is being
# changed, nobody finds another page than the one asked for, and somebody can always
# go on until all are done. The last runs leave out a step the protocol needs, and
# have to come out BROKEN.
def run(readers, writers, evictors, rounds, look_again=True, wait=True, withdraw_on_evict=True):
    n = readers + writers + evictors
    kind = lambda t: 'R' if t < readers else 'W' if t < readers + writers else 'E'
    # page in the frame, readable_as, marks, pins, shared holders, exclusive holder,
    # shard latch holder, being changed, then (step, rounds done) of every thread
    start = (1, 0, (0,) * readers, 0, 0, -1, -1, 0, tuple(('idle', 0) for _ in range(n)))
    seen, todo = {start}, [start]

    def steps(s, t):
        page, readable, marks, pins, shared, excl, shard, changing, procs = s
        step, done = procs[t]
        def to(name, page=page, readable=readable, marks=marks, pins=pins, shared=shared, excl=excl,
               shard=shard, changing=changing, finished=0):
            p = procs[:t] + ((name, done + finished),) + procs[t + 1:]
            return [(page, readable, marks, pins, shared, excl, shard, changing, p)]
        mark = lambda v: marks[:t] + (v,) + marks[t + 1:]
        if step == 'idle':
            if done == rounds: return []
            return to({'R': 'find', 'W': 'pin', 'E': 'shard'}[kind(t)])
        if kind(t) == 'R':
            if step == 'find': return to('mark' if readable == 1 else 'pin')
            if step == 'mark': return to('look', marks=mark(1))
            if step == 'look':
                return to('read' if readable == 1 or not look_again else 'unmark')
            if step == 'read': return to('leave')
            if step == 'leave': return to('idle', marks=mark(0), finished=1)
            if step == 'unmark': return to('pin', marks=mark(0))
        if step == 'pin':            # FetchPage. Not in the frame: read it elsewhere.
            if shard != -1: return []
            return to('latch', pins=pins + 1) if page == 1 else to('idle', finished=1)
        if kind(t) == 'R':
            if step == 'latch': return [] if excl != -1 else to('allow', shared=shared + 1)
            if step == 'allow': return to('unlatch', readable=1)
            if step == 'unlatch': return to('unpin', shared=shared - 1)
        if kind(t) == 'W':
            if step == 'latch': return [] if excl != -1 or shared else to('withdraw', excl=t)
            if step == 'withdraw':   # nothing to withdraw: whoever did so has waited
                return to('wait' if wait and readable else 'change', readable=0)
            if step == 'wait': return [] if any(marks) else to('change')
            if step == 'change': return to('changed', changing=1)
            if step == 'changed': return to('unlatch', changing=0)
            if step == 'unlatch': return to('unpin', excl=-1)
        if step == 'unpin': return [] if shard != -1 else to('idle', pins=pins - 1, finished=1)
        if step == 'shard':          # eviction holds the shard latch all the way
            if shard != -1: return []
            return to('withdraw', shard=t) if pins == 0 else to('idle', finished=1)
        if step == 'withdraw':
            return to('wait' if wait and readable else 'change',
                      readable=0 if withdraw_on_evict else readable)
        if step == 'wait': return [] if any(marks) and withdraw_on_evict else to('change')
        if step == 'change': return to('changed', changing=1, page=3 - page)
        if step == 'changed': return to('idle', changing=0, shard=-1, finished=1)

    while todo:
        s = todo.pop()
        page, _, marks, pins, shared, excl, _, changing, procs = s
        reading = any(p[0] == 'read' for p in procs)
        if reading and changing: return f'BROKEN: read while being changed, after {len(seen)} states'
        if reading and page != 1: return f'BROKEN: read another page, after {len(seen)} states'
        following = [x for t in range(n) for x in steps(s, t)]
        if not following:
            if any(p != ('idle', rounds) for p in procs): return f'STUCK: {s}'
            if any(marks) or pins or shared or excl != -1: return f'LEFT BEHIND: {s}'
        for x in following:
            if x not in seen:
                seen.add(x)
                todo.append(x)
    return f'ok, {len(seen)} states'


for a in [(1, 1, 0, 3), (1, 0, 1, 4), (2, 1, 0, 2), (1, 1, 1, 3), (2, 0, 1, 3), (2, 1, 1, 2), (1, 2, 1, 2)]:
    print('%d readers, %d writers, %d evictors, %d rounds:' % a, run(*a))
print('must be broken, no second look:', run(1, 1, 0, 2, look_again=False))
print('must be broken, not waiting:', run(1, 1, 0, 2, wait=False))
print('must be broken, eviction does not withdraw:', run(1, 0, 1, 2, withdraw_on_evict=False))
