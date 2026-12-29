# Runs random queries with window functions in Slate and SQLite and reports the
# ones they answer differently.
#
#   python3 scripts/checks/compare_windows.py build/release/tools/slate-cli WORKDIR SECONDS SEED
#
# WORKDIR must not exist yet; it is created, and left behind for inspection.
import os, random, sqlite3, subprocess, sys, time

cli, workdir, seconds, seed = sys.argv[1], sys.argv[2], float(sys.argv[3]), int(sys.argv[4])
if os.path.exists(workdir):
    sys.exit(workdir + ' already exists')
os.makedirs(workdir)
rng = random.Random(seed)


def key():
    return rng.choice(['v', 'g', 'w', 'v % 3', "w || 'x'", 'id'])


def order(total):
    keys = [k + rng.choice(['', ' DESC']) for k in {key() for _ in range(rng.randint(1, 2))}]
    if total:
        keys.append('id' + rng.choice(['', ' DESC']))
    return 'ORDER BY ' + ', '.join(keys)


def frame():
    if rng.random() < .3:
        return rng.choice(['', 'RANGE UNBOUNDED PRECEDING', 'RANGE CURRENT ROW',
                           'RANGE BETWEEN CURRENT ROW AND UNBOUNDED FOLLOWING',
                           'RANGE BETWEEN UNBOUNDED PRECEDING AND UNBOUNDED FOLLOWING'])
    n = lambda: rng.choice([0, 1, 2, 3, 7, 50])
    bounds = [(0, 'UNBOUNDED PRECEDING'), (1, f'{n()} PRECEDING'), (2, 'CURRENT ROW'),
              (3, f'{n()} FOLLOWING'), (4, 'UNBOUNDED FOLLOWING')]
    a = rng.choice(bounds[:4])
    b = rng.choice([x for x in bounds[1:] if x[0] >= a[0]])
    if a[0] == b[0] != 2:
        b = (b[0], f'{n()} ' + b[1].split()[1])
    return f'ROWS BETWEEN {a[1]} AND {b[1]}'


def call(grouped):
    v = 'SUM(v)' if grouped else 'v'
    w = 'MAX(w)' if grouped else 'w'
    if grouped:
        part = rng.choice(['', 'PARTITION BY g % 2', 'PARTITION BY COUNT(*)'])
        by = rng.choice([f'ORDER BY {v}, g', 'ORDER BY COUNT(*) DESC, g', 'ORDER BY g'])
        loose = by
    else:
        part = rng.choice(['', '']) if rng.random() < .3 else 'PARTITION BY ' + key()
        by, loose = order(True), rng.choice([order(False), ''])
    r = rng.random()
    if r < .3:
        f = rng.choice(['RANK()', 'DENSE_RANK()', 'CUME_DIST()', 'PERCENT_RANK()'])
        return f'{f} OVER ({part} {loose})'
    if r < .5:
        f = rng.choice(['ROW_NUMBER()', f'NTILE({rng.randint(1, 9)})', f'LAG({v})', f'LEAD({w})',
                        f'LAG({w}, {rng.randint(0, 4)}, \'none\')', f'LEAD({v}, 2, -1)'])
        return f'{f} OVER ({part} {by})'
    f = rng.choice([f'SUM({v})', f'COUNT({v})', 'COUNT(*)', f'MIN({w})', f'MAX({v})', f'MIN({v})',
                    f'MAX({w})', f'AVG({v})', f'FIRST_VALUE({w})', f'LAST_VALUE({v})',
                    f'NTH_VALUE({w}, {rng.randint(1, 4)})'])
    return f'{f} OVER ({part} {by} {frame()})'


def query():
    if rng.random() < .25:
        calls = ', '.join(call(True) for _ in range(rng.randint(1, 3)))
        return f'SELECT g, {calls} FROM t GROUP BY g ORDER BY g'
    calls = ', '.join(call(False) for _ in range(rng.randint(1, 3)))
    where = rng.choice(['', '', 'WHERE v > 3', 'WHERE id < 40', 'WHERE v = 5', 'WHERE id > 9999'])
    return f'SELECT id, {calls} FROM t {where} ORDER BY id'


def text(value):
    if value is None:
        return 'NULL'
    return value


def same(slate, lite):
    if isinstance(lite, float):
        try:
            return abs(float(slate) - lite) <= 1e-9 * max(1, abs(lite))
        except ValueError:
            return False
    return slate == str(text(lite))


queries = differ = rounds = 0
end = time.time() + seconds
while time.time() < end and differ < 5:
    rounds += 1
    lite = sqlite3.connect(':memory:')
    setup = ['CREATE TABLE t (id INTEGER PRIMARY KEY NOT NULL, g INTEGER, v INTEGER, w VARCHAR(20))']
    if rng.random() < .5:
        setup.append('CREATE INDEX t_v ON t (v)')
    rows = []
    for i in range(rng.choice([1, 5, 60, 300])):
        g = 'NULL' if rng.random() < .1 else rng.randint(0, 5)
        v = 'NULL' if rng.random() < .15 else rng.randint(-5, 12)
        w = 'NULL' if rng.random() < .15 else "'%s'" % (rng.choice('abcd') * rng.randint(1, 9))
        rows.append(f'({i}, {g}, {v}, {w})')
    rng.shuffle(rows)
    setup.append('INSERT INTO t VALUES ' + ', '.join(rows))
    for sql in setup:
        lite.execute(sql)
    batch = [query() for _ in range(60)]
    script = ';\n'.join(setup) + ';\n' + ''.join(f"SELECT 'mark{i}';\n{q};\n" for i, q in enumerate(batch))
    ran = subprocess.run([cli, f'{workdir}/{rounds}.slate'], input=script, capture_output=True,
                         text=True, timeout=60)
    if ran.returncode:
        print('EXIT', ran.returncode, ran.stderr[-300:])
        differ += 1
        continue
    for i, sql in enumerate(batch):
        queries += 1
        want = lite.execute(sql).fetchall()
        part = ran.stdout.split(f'| mark{i} ', 1)[1].split('| mark', 1)[0]
        lines = [l for l in part.split('\n') if l.startswith('| ')]
        got = [[c.strip() for c in l.strip().strip('|').split('|')] for l in lines]
        got = [g for g in got if g[0] not in ('id', 'g') and g != ['column1']]
        if 'Error' in part or len(got) != len(want) or not all(
                len(a) == len(b) and all(same(x, y) for x, y in zip(a, b)) for a, b in zip(got, want)):
            differ += 1
            print('DIFFERENT', sql)
            if 'Error' in part:
                print('  ', part[part.index('Error'):][:200])
            for a, b in zip(got, want):
                if not all(same(x, y) for x, y in zip(a, b)):
                    print('   slate ', a, '\n   sqlite', b)
                    break
print(f'{rounds} rounds, {queries} queries, {differ} different')
sys.exit(1 if differ else 0)
