# Runs random writes against tables tied together by foreign keys and CHECKs in
# Slate and SQLite, and reports the first statement after which they differ.
#
#   python3 scripts/checks/compare_foreign_keys.py build/release/tools/slate-cli WORKDIR SECONDS SEED
#
# WORKDIR must not exist yet; it is created, and left behind for inspection.
import os, random, sqlite3, subprocess, sys, time

cli, workdir, seconds, seed = sys.argv[1], sys.argv[2], float(sys.argv[3]), int(sys.argv[4])
if os.path.exists(workdir):
    sys.exit(workdir + ' already exists')
os.makedirs(workdir)
rng = random.Random(seed)
ACTIONS = ['NO ACTION', 'CASCADE', 'SET NULL', 'SET DEFAULT', 'RESTRICT']


def schema():
    def ref(table):
        return (f'REFERENCES {table} ON DELETE {rng.choice(ACTIONS)} '
                f'ON UPDATE {rng.choice(ACTIONS)}')
    out = ['CREATE TABLE a (id INTEGER PRIMARY KEY NOT NULL, up INTEGER DEFAULT 1 %s)' % ref('a (id)'),
           'CREATE TABLE b (id INTEGER PRIMARY KEY NOT NULL, x INTEGER DEFAULT 2 %s, '
           'y INTEGER %s, CHECK (x <> 7))' % (ref('a (id)'), ref('a (id)')),
           'CREATE TABLE c (id INTEGER PRIMARY KEY NOT NULL, x INTEGER DEFAULT 3 %s, '
           'y INTEGER %s)' % (ref('b (id)'), ref('a (id)'))]
    for name, on in (('a_up', 'a (up)'), ('b_x', 'b (x)'), ('c_x', 'c (x)'), ('c_y', 'c (y)')):
        if rng.random() < .5:
            out.append(f'CREATE INDEX {name} ON {on}')
    return out


def value():
    return 'NULL' if rng.random() < .25 else str(rng.randint(0, 12))


def where():
    return rng.choice([f'id = {rng.randint(0, 12)}', f'id < {rng.randint(0, 6)}',
                       f'id > {rng.randint(6, 12)}', f'id IN ({rng.randint(0, 12)}, {rng.randint(0, 12)})'])


def statement():
    table = rng.choice('aabc')
    columns = ['up'] if table == 'a' else ['x', 'y']
    r = rng.random()
    if r < .5:
        rows = ', '.join('(%d, %s)' % (rng.randint(0, 12), ', '.join(value() for _ in columns))
                         for _ in range(rng.choice([1, 1, 2, 4])))
        return f'INSERT INTO {table} VALUES {rows}'
    if r < .65:
        return f'UPDATE {table} SET {rng.choice(columns)} = {value()} WHERE {where()}'
    if r < .8:
        return f'UPDATE {table} SET id = {rng.randint(0, 12)} WHERE id = {rng.randint(0, 12)}'
    return f'DELETE FROM {table} WHERE {where()}'


LOOK = "SELECT 'a', id, up, 0 FROM a UNION ALL SELECT 'b', id, x, y FROM b " \
       "UNION ALL SELECT 'c', id, x, y FROM c ORDER BY 1, 2"
rounds = statements = refused = differ = 0
end = time.time() + seconds
while time.time() < end and differ < 5:
    rounds += 1
    path = f'{workdir}/{rounds}.slate'
    ddl = schema()
    lite = sqlite3.connect(':memory:', isolation_level=None)
    lite.execute('PRAGMA foreign_keys = ON')
    for sql in ddl:
        lite.execute(sql)
    work, expected = [], []
    for _ in range(80):
        sql = statement()
        try:
            lite.execute(sql)
            ok = True
        except sqlite3.Error:
            ok = False
        work.append(sql)
        expected.append((ok, [tuple('NULL' if v is None else str(v) for v in row)
                              for row in lite.execute(LOOK)]))
    text = ';\n'.join(ddl) + ';\n' + ''.join(
        f"SELECT 'mark{i}';\n{sql};\nSELECT 'look{i}';\n{LOOK};\n" for i, sql in enumerate(work)) + "SELECT 'mark-end';\n"
    ran = subprocess.run([cli, path], input=text, capture_output=True, text=True, timeout=60)
    if ran.returncode:
        print('EXIT', ran.returncode, ran.stderr[-300:])
        differ += 1
        continue
    for i, (ok, rows) in enumerate(expected):
        part = ran.stdout.split(f"| mark{i} ", 1)[1]
        did, rest = part.split(f"| look{i} ", 1)
        rest = rest.split("| mark", 1)[0]
        got_ok = 'Error' not in did
        got = [tuple(x.strip() for x in line.strip().strip('|').split('|'))
               for line in rest.split('\n') if line.startswith(('| a ', '| b ', '| c '))]
        statements += 1
        refused += not ok
        if got_ok != ok or got != rows:
            differ += 1
            print('DIFFERENT after', work[i], '\n sqlite', ok, rows, '\n slate ', got_ok, got)
            print(' ', ';\n  '.join(ddl))
            print('  error:', [l for l in did.split('\n') if 'Error' in l])
            print('  before:', expected[i - 1][1] if i else [])
            break
print(f'{rounds} rounds, {statements} statements, {refused} refused by both, {differ} different')
sys.exit(1 if differ else 0)
