# Kills Slate after defining and altering tables with foreign keys, CHECKs and
# views, then recovers from its log cut at many points. Whatever tables are there
# must still have their constraints, and whatever view is there must work.
#
#   python3 scripts/checks/crash_sweep_constraints.py build/debug/tools/slate-cli WORKDIR COUNT
#
# WORKDIR must not exist yet; it is created, and left behind for inspection.
import concurrent.futures, os, random, shutil, signal, subprocess, sys, time
from collections import Counter

cli, workdir, count = sys.argv[1], sys.argv[2], int(sys.argv[3])
if os.path.exists(workdir):
    sys.exit(workdir + ' already exists')
base = workdir + '/base'
os.makedirs(base)
SQL = """CREATE TABLE p (junk INTEGER, id INTEGER PRIMARY KEY);
INSERT INTO p VALUES (0, 1), (0, 2), (0, 3);
CREATE TABLE c (junk INTEGER, pid INTEGER REFERENCES p ON DELETE CASCADE, n INTEGER CHECK (n > 0));
INSERT INTO c VALUES (0, 1, 1), (0, 2, 2), (0, 3, 3);
CREATE VIEW v AS SELECT c.pid, c.n FROM c JOIN p ON p.id = c.pid;
ALTER TABLE p ADD COLUMN extra INTEGER DEFAULT 4;
ALTER TABLE p DROP COLUMN junk;
ALTER TABLE c DROP COLUMN junk;
BEGIN;
ALTER TABLE c DROP CONSTRAINT c_n_check;
DROP VIEW v;
ROLLBACK;
DELETE FROM p WHERE id = 3;
BEGIN;
DELETE FROM p WHERE id = 2;
DROP VIEW v;
ALTER TABLE c DROP CONSTRAINT c_pid_fkey;
INSERT INTO c VALUES (77, 5);
SELECT 424242 AS q;
"""
p = subprocess.Popen([cli, base + '/s.slate'], stdin=subprocess.PIPE,
                     stdout=open(base + '/out', 'w'), stderr=subprocess.STDOUT, text=True)
p.stdin.write(SQL)
p.stdin.flush()
for _ in range(200):
    time.sleep(.05)
    if '424242' in open(base + '/out').read():
        break
p.send_signal(signal.SIGKILL)
p.wait()
errors = [line for line in open(base + '/out') if 'Error' in line]
assert not errors, errors
size = os.path.getsize(base + '/s.slate.wal')
rng = random.Random(5)
cuts = sorted(rng.sample(range(4096, size), count) + [size])

LOOK = """SELECT COUNT(*) AS a FROM p;
SELECT COUNT(*) AS a FROM c;
SELECT COUNT(*) AS a FROM v;
SELECT COUNT(*) AS a FROM c WHERE pid NOT IN (SELECT id FROM p) OR n <= 0;
SELECT COUNT(*) AS a FROM slate_constraints WHERE table_oid NOT IN (SELECT table_oid FROM slate_tables);
INSERT INTO c (pid, n) VALUES (50, 1);
INSERT INTO c (pid, n) VALUES (1, 0);
INSERT INTO p (id) VALUES (60);
INSERT INTO c (pid, n) VALUES (60, 1);
DELETE FROM p WHERE id = 60;
SELECT COUNT(*) AS a FROM c WHERE pid = 60;
"""


def answers(text):
    out = []
    for line in text.split('\n'):
        while line.startswith('slate> '):
            line = line[7:]
        if line.startswith('| '):
            value = line.strip('| ').strip()
            if value != 'a':
                out.append(value)
        elif line.startswith('Error'):
            out.append(line)
        elif 'affected' in line:
            out.append('done')
    return out


def one(cut):
    where = f'{workdir}/c{cut}'
    os.makedirs(where)
    for name in ('s.slate', 's.slate.wal'):
        shutil.copy(f'{base}/{name}', where)
    os.truncate(where + '/s.slate.wal', cut)
    try:
        ran = subprocess.run([cli, where + '/s.slate'], input=LOOK, capture_output=True, text=True,
                             timeout=40)
    except subprocess.TimeoutExpired:
        return cut, 'TIMEOUT'
    got = answers(ran.stdout)
    if ran.returncode or len(got) != 11:
        return cut, f'BROKEN {ran.returncode} {got} {ran.stderr[-200:]}'
    shutil.rmtree(where)
    if got[4] != '0':
        return cut, 'CONSTRAINT OF NO TABLE'
    if 'no such table' in got[0]:
        return cut, 'ok, no parent' if 'no such table' in got[1] else 'CHILD WITHOUT PARENT'
    if 'no such table' in got[1]:
        return cut, 'ok, parent only' if 'no such table' in got[2] else 'VIEW WITHOUT TABLE'
    if got[3] != '0':
        return cut, f'ROWS THAT BREAK THE RULES {got}'
    if 'c_pid_fkey' not in got[5] or 'c_n_check' not in got[6]:
        return cut, f'CONSTRAINT LOST {got}'
    if got[7:] != ['done', 'done', 'done', '0']:
        return cut, f'CASCADE LOST {got}'
    if 'no such table' in got[2]:
        return cut, 'ok, no view yet'
    return cut, 'ok, all there' if got[2] == got[1] else f'VIEW DIFFERS {got}'


with concurrent.futures.ThreadPoolExecutor(3) as pool:
    results = list(pool.map(one, cuts))
print('wal', size, Counter(result[:40] for _, result in results))
bad = [r for r in results if not r[1].startswith('ok')]
for cut, result in bad[:8]:
    print(cut, result[:500])
sys.exit(1 if bad else 0)
