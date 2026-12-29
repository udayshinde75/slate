# Kills Slate at random moments, again and again on the same databases, and checks
# each time that what is there is what was committed. Some of the kills hit the
# recovery from the last one. The sweeps next to this start from a new database,
# whose log covers every page from its beginning; here most pages are older.
#
#   python3 scripts/checks/crash_repeat.py build/release/tools/slate-cli WORKDIR SECONDS SEED [OTHER-CLI]
#
# With OTHER-CLI, a second version, the two take turns on each file. WORKDIR must
# not exist yet; it is created, and databases that failed are left in it.
from collections import Counter
import concurrent.futures as cf, os, random, subprocess, sys, time

clis = [sys.argv[1]] + sys.argv[5:6]
workdir, seconds, seed = sys.argv[2], float(sys.argv[3]), int(sys.argv[4])
if os.path.exists(workdir):
    sys.exit(workdir + ' already exists')
os.makedirs(workdir)
end = time.time() + seconds
MAKE = ('CREATE TABLE {0} (id INTEGER PRIMARY KEY, n INTEGER, s VARCHAR(400));\n'
        'CREATE INDEX {0}_s ON {0} (s);\nCREATE INDEX {0}_n ON {0} (n);\n')


# One round of work: a list of (sql, what the tables hold once it has been carried out).
def work(rng, model, big):
    out, tables = [], {t: dict(rows) for t, rows in model.items()}

    def change(tables):
        t = rng.choice(sorted(tables))
        rows, q, k = tables[t], rng.random(), rng.randrange(big)
        text = lambda: rng.choice('abcxyz') * rng.randrange(1, rng.choice([20, 390]))
        if q < .55:
            fresh = [i for i in {rng.randrange(big) for _ in range(rng.choice([1, 1, 8]))} if i not in rows]
            if not fresh:
                return ''
            for i in fresh:
                rows[i] = (rng.randrange(9), text())
            return f'INSERT INTO {t} VALUES ' + ', '.join(f"({i}, {rows[i][0]}, '{rows[i][1]}')" for i in fresh) + ';\n'
        if q < .78:
            s, hit = text(), [i for i in rows if k <= i < k + 5]
            for i in hit:
                rows[i] = (rows[i][0], s)
            return f"UPDATE {t} SET s = '{s}' WHERE id >= {k} AND id < {k + 5};\n"
        span = rng.choice([1, 5, 5, big // 3])
        for i in [i for i in rows if k <= i < k + span]:
            del rows[i]
        return f'DELETE FROM {t} WHERE id >= {k} AND id < {k + span};\n'

    for _ in range(rng.randrange(5, 60)):
        q = rng.random()
        if q < .8:
            sql = change(tables)
        elif q < .9:
            after = {t: dict(rows) for t, rows in tables.items()}
            sql = 'BEGIN;\n' + ''.join(change(after) for _ in range(rng.randrange(1, 12)))
            if rng.random() < .5:
                sql, tables = sql + 'COMMIT;\n', after
            else:
                sql += 'ROLLBACK;\n'
        elif q < .96:
            t = rng.choice(sorted(tables))
            sql = f'BEGIN;\nDROP INDEX {t}_s;\nCREATE INDEX {t}_s ON {t} (s);\nCOMMIT;\n'
        else:
            t = rng.choice(sorted(tables))
            sql, tables[t] = f'BEGIN;\nDROP TABLE {t};\n' + MAKE.format(t) + 'COMMIT;\n', {}
        out.append((sql, {t: dict(rows) for t, rows in tables.items()}))
    return out


def start(cli, path, sql):
    p = subprocess.Popen([cli, path], stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    try:
        p.stdin.write(sql.encode())
        p.stdin.flush()
    except BrokenPipeError:
        pass
    return p


# What the tables hold, read from the table itself and through each index.
LOOK = ''.join(f"SELECT '{t}{w}', id, n, s FROM {t} {rest};\n" for t in 'tu' for w, rest in
               (('0', ''), ('1', 'ORDER BY id LIMIT 99999'), ('2', 'ORDER BY s LIMIT 99999'), ('3', 'ORDER BY n LIMIT 99999')))


def look(cli, path):
    o = subprocess.run([cli, path], input=LOOK, capture_output=True, text=True, timeout=60)
    o = o.stdout + o.stderr
    got = {t + w: {} for t in 'tu' for w in '0123'}
    twice = False
    for line in o.split('\n'):
        c = [x.strip() for x in line.strip().strip('|').split('|')]
        if len(c) == 4 and c[0] in got:
            twice |= int(c[1]) in got[c[0]]
            got[c[0]][int(c[1])] = (int(c[2]), c[3])
    if 'cannot open' in o or 'rror' in o or twice:
        return None, o[-300:]
    for t in 'tu':
        for w in '123':
            if got[t + w] != got[t + '0']:
                return None, f'index {w} of {t} disagrees with the table'
    return {t: got[t + '0'] for t in 'tu'}, ''


def one(number):
    rng, path, count = random.Random(f'{seed}/{number}'), f'{workdir}/{number}.slate', Counter()
    big, model, turn = rng.choice([60, 200, 600]), {'t': {}, 'u': {}}, 0
    p = start(clis[0], path, MAKE.format('t') + MAKE.format('u'))
    p.communicate()
    for step in range(rng.randrange(4, 16)):
        if time.time() > end:
            break
        cli, turn = clis[turn % len(clis)], turn + 1
        steps = work(rng, model, big)
        killed = rng.random() < .7
        p = start(cli, path, ''.join(f"{sql}SELECT 'done{i}';\n" for i, (sql, _) in enumerate(steps)))
        if killed:
            stop, seen = rng.randrange(len(steps)), b''
            while f'| done{stop} '.encode() not in seen:
                more = p.stdout.read1(65536)
                if not more:
                    break
                seen += more
            time.sleep(rng.random() * .003)
            p.kill()
            seen += p.stdout.read()
            p.wait()
        else:
            seen = p.communicate()[0]
        count['killed' if killed else 'closed'] += 1
        done = max([i for i in range(len(steps)) if f'| done{i} '.encode() in seen], default=-1)
        if b'rror' in seen or (not killed and done != len(steps) - 1):
            return count, f'{path} step {step}: a statement failed: ' + seen.decode()[-300:]
        while rng.random() < .3:   # and again, while it recovers
            p = start(clis[turn % len(clis)], path, '')
            time.sleep(rng.random() * .02)
            p.kill()
            p.wait()
            count['killed again'] += 1
        now, why = look(clis[turn % len(clis)], path)
        turn += 1
        # Everything that was reported done, and perhaps more of what was sent.
        states = ([model] + [after for _, after in steps])[done + 1:]
        if now is None:
            return count, f'{path} step {step}: {why}'
        if now not in states:
            return count, f'{path} step {step}: not what was committed, {[len(r) for r in now.values()]} rows'
        model = now
    for f in (path, path + '.wal'):
        os.remove(f)
    return count, None


total, failed, number = Counter(), 0, 0
with cf.ThreadPoolExecutor(max_workers=6) as pool:
    waiting = set()
    while time.time() < end and failed < 10:
        while len(waiting) < 6:
            waiting.add(pool.submit(one, number))
            number += 1
        ready, waiting = cf.wait(waiting, return_when=cf.FIRST_COMPLETED)
        for f in ready:
            count, why = f.result()
            total += count
            if why:
                failed += 1
                print('WRONG', why)
    for f in cf.as_completed(waiting):
        count, why = f.result()
        total += count
        if why:
            failed += 1
            print('WRONG', why)
print(f'{number} databases, {dict(total)}, wrong {failed}')
sys.exit(1 if failed else 0)
