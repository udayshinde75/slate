# Checks the textbook against the repository. Changes nothing.
#
#   python3 docs/textbook/tools/check_book.py
#
# It reports
#   * project files without an entry in the reference
#   * links to files, lines or headings that do not exist
#   * "file.cpp:123" references whose line does not exist
#   * functions defined in src/, include/, tools/ whose name is in no reference page
#   * findings (R-n) that are used but not defined in chapter 20
#   * Mermaid blocks with an unknown first word, and code fences left open
# and ends with code 1 if there is anything.
import os
import re
import subprocess
import sys
from urllib.parse import unquote

BOOK = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
ROOT = os.path.dirname(os.path.dirname(BOOK))
REFERENCE = os.path.join(BOOK, 'reference')
problems = []


def read(path):
    with open(path, encoding='utf-8', errors='replace') as f:
        return f.read()


pages = sorted(os.path.join(d, f) for d, _, fs in os.walk(BOOK) for f in fs if f.endswith('.md'))
text = {p: read(p) for p in pages}
tracked = subprocess.run(['git', 'ls-files'], cwd=ROOT, capture_output=True, text=True).stdout.split('\n')
tracked = [f for f in tracked if f and not f.startswith('docs/textbook/')]


def rel(path):
    return os.path.relpath(path, BOOK)


# --- every project file has an entry ---------------------------------------
# A page of its own, or its name in the README of its folder in the reference
# (or of a folder above it).
def documented(name):
    if os.path.exists(os.path.join(REFERENCE, name + '.md')):
        return True
    folder = os.path.dirname(name)
    while True:
        index = os.path.join(REFERENCE, folder, 'README.md')
        if index in text:
            short = os.path.relpath(name, folder) if folder else name
            stem = os.path.splitext(os.path.basename(name))[0]
            if short in text[index] or os.path.basename(name) in text[index] or f'`{stem}`' in text[index]:
                return True
        if not folder:
            return False
        folder = os.path.dirname(folder)


covered = [f for f in tracked if documented(f)]
for f in tracked:
    if f not in covered:
        problems.append(f'no entry in the reference: {f}')


# --- links -------------------------------------------------------------------
def anchor(heading):
    heading = re.sub(r'<!--.*?-->', '', heading)
    heading = re.sub(r'\[([^\]]*)\]\([^)]*\)', r'\1', heading).strip().lower()
    return re.sub(r'[^\w\- ]', '', heading).replace(' ', '-')


def without_code(t):
    return re.sub(r'```.*?```', '', t, flags=re.S)


anchors = {}
for p, t in text.items():
    seen = {}
    anchors[p] = set()
    for h in re.findall(r'^#{1,6} (.+)$', without_code(t), re.M):
        a = anchor(h)
        n = seen.get(a, 0)
        seen[a] = n + 1
        anchors[p].add(a if n == 0 else f'{a}-{n}')

lines_of = {}
links = 0
for p, t in text.items():
    for target in re.findall(r'(?<!!)\[[^\]]*\]\(([^)\s]+)\)', without_code(t)):
        if re.match(r'[a-z]+:', target):
            continue
        links += 1
        file, _, fragment = target.partition('#')
        path = os.path.normpath(os.path.join(os.path.dirname(p), unquote(file))) if file else p
        if not os.path.exists(path):
            problems.append(f'{rel(p)}: link to nothing: {target}')
        elif re.fullmatch(r'L\d+(-L\d+)?', fragment):
            if path not in lines_of:
                lines_of[path] = read(path).count('\n') + 1
            if int(re.findall(r'\d+', fragment)[-1]) > lines_of[path]:
                problems.append(f'{rel(p)}: line does not exist: {target}')
        elif fragment and path in anchors and fragment not in anchors[path]:
            problems.append(f'{rel(p)}: no such heading: {target}')

# --- "file.cpp:123" -----------------------------------------------------------
by_name = {}
for f in tracked:
    by_name.setdefault(os.path.basename(f), []).append(f)
    by_name.setdefault(f, []).append(f)
references = 0
for p, t in text.items():
    for name, line in re.findall(r'([\w./-]+\.(?:cpp|h|py|md|txt|yml|json)):(\d+)', without_code(t)):
        found = by_name.get(name) or [f for f in tracked if f.endswith('/' + name)]
        if not found:
            problems.append(f'{rel(p)}: no such file: {name}:{line}')
            continue
        references += 1
        longest = 0
        for f in found:
            path = os.path.join(ROOT, f)
            if path not in lines_of:
                lines_of[path] = read(path).count('\n') + 1
            longest = max(longest, lines_of[path])
        if int(line) > longest:
            problems.append(f'{rel(p)}: line does not exist: {name}:{line}')

# --- functions ----------------------------------------------------------------
# A rough search for definitions, independent of the tool that wrote the pages.
reference_text = ' '.join(t for p, t in text.items() if p.startswith(REFERENCE))
words = set(re.findall(r'[A-Za-z_~][\w~]*', reference_text))
functions = missing = 0
not_functions = {'if', 'for', 'while', 'switch', 'return', 'catch', 'sizeof', 'defined', 'alignas',
                 'static_assert', 'decltype', 'assert', 'main', '__attribute__', 'transform', 'any_of', 'all_of',
                 'none_of', 'is_permutation', 'iota', 'isdigit', '__builtin_sub_overflow'}
for f in tracked:
    if not f.startswith(('src/', 'include/', 'tools/', 'examples/', 'benchmarks/')) or not f.endswith(('.cpp', '.h')):
        continue
    for m in re.finditer(r'^(?!\s*(?://|#|return|else|case))[\w:<>,&*\s\[\]]*?\b(?:\w+::)*(~?[A-Za-z_]\w*)\([^;{}]*\)[^;{}()]*\{',
                         read(os.path.join(ROOT, f)), re.M):
        name = m.group(1)
        if name in not_functions or name.isupper():
            continue
        functions += 1
        if name not in words:
            missing += 1
            problems.append(f'function in no reference page: {name} in {f}')

# --- findings -----------------------------------------------------------------
used = {n for p, t in text.items() for n in re.findall(r'\bR-(\d+)\b', t)}
chapter = next((p for p in pages if os.path.basename(p).startswith('20_')), None)
defined = set(re.findall(r'^#{2,4} R-(\d+)\b', text[chapter], re.M)) if chapter else set()
for n in sorted(used - defined, key=int):
    problems.append(f'finding R-{n} is used but not defined in chapter 20')

# --- diagrams and fences --------------------------------------------------------
diagrams = 0
for p, t in text.items():
    if len(re.findall(r'^\s*```', t, re.M)) % 2:
        problems.append(f'{rel(p)}: a code fence is left open')
    for body in re.findall(r'```mermaid\n(.*?)```', t, re.S):
        diagrams += 1
        first = body.strip().split()[0] if body.strip() else ''
        if first not in ('flowchart', 'graph', 'sequenceDiagram', 'stateDiagram-v2', 'classDiagram', 'erDiagram'):
            problems.append(f'{rel(p)}: diagram begins with {first!r}')

print(f'pages {len(pages)}, words {sum(len(t.split()) for t in text.values()):,}')
print(f'project files with an entry: {len(covered)} of {len(tracked)} ({100 * len(covered) / len(tracked):.1f}%)')
print(f'functions found by a rough search: {functions}, in no page: {missing}')
print(f'links {links:,}, file:line references {references:,}, diagrams {diagrams}, findings {len(defined)}')
print(f'problems: {len(problems)}')
for problem in problems[:60]:
    print('  ', problem)
if len(problems) > 60:
    print(f'   … and {len(problems) - 60} more')
sys.exit(1 if problems else 0)
