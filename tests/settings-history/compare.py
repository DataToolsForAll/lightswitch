# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Lightswitch contributors
"""compare.py <work folder> <source tree> <new version's program> <old tag> [old tag...]

The settings test itself (see run.sh). For each old version, on one private hive:
  old fills it -> new reads it -> new changes it -> old reads that -> old changes it -> new reads that
and settings files both ways. What both versions know must be read the same by both; what only one
knows must still be there when the other has been at the settings. Prints each difference; the ones
that are known and harmless are listed with their reason. Ends with 1 when there is another.
"""
import os
import re
import shutil
import subprocess
import sys

sys.stdout.reconfigure(encoding='utf-8')
work, tree, new = sys.argv[1:4]
tags = sys.argv[4:]
hives = os.path.join(work, 'hives')
shutil.rmtree(hives, ignore_errors=True)
os.makedirs(hives)
problems, checks, known = [], 0, {}


def run(version, hive, *args, fails=False, **more):
    env = dict(os.environ, **more, LS_HIVE=os.path.join(hives, hive).replace('/', '\\'), LOCALAPPDATA=os.path.join(hives, 'local'))
    os.makedirs(env['LOCALAPPDATA'], exist_ok=True)
    r = subprocess.run([os.path.join(work, version + '.exe'), *args], env=env, capture_output=True, timeout=120)
    if r.returncode and not fails:
        sys.exit(f'{version} {args}: exit code {r.returncode}\n{r.stdout.decode("utf-8", "replace")}')
    return r.stdout.decode('utf-8') if not fails else (r.returncode, r.stdout.decode('utf-8'))


def copy(hive, to):
    # (with its logs: a hive's newest changes can still be in them)
    for f in os.listdir(hives):
        if f == hive or re.fullmatch(re.escape(hive) + r'\.LOG\d', f):
            shutil.copy(os.path.join(hives, f), os.path.join(hives, to + f[len(hive):]))


def lines(text):
    return dict(line.split('\t', 1) for line in text.replace('\r', '').split('\n') if line and not line.startswith('#has'))


def dump(version, hive):
    copy(hive, 'dumped')  # (a dump applies the scenes)
    text = run(version, 'dumped', 'dump')
    for f in os.listdir(hives):
        if f.startswith('dumped'):
            os.remove(os.path.join(hives, f))
    return set(re.findall(r'^#has\t([^\r\n]+)', text, re.M)), lines(text)


def raw(version, hive):
    return lines(run(version, hive, 'raw'))


effects = {}  # how many effects a version knows, from its source


def effect_count(version, src):
    text = open(os.path.join(src, 'Lightswitch', 'lighting', 'Lighting.hpp'), encoding='utf-8').read()
    body = re.search(r'enum class Effect : int\s*\{(.*?)\};', text, re.S).group(1)
    names = re.findall(r'^\s*(\w+)\s*(?:=\s*\d+)?,?\s*(?:///<.*)?$', re.sub(r'^\s*//.*$', '', body, flags=re.M), re.M)
    effects[version] = names.index('Count')


def expected(name, value, reader):
    """What a version reads for a look with an effect that came after it: its own last effect, or in
    a scene's text one color. And for a rule on a ready-made scene: a name no saved scene has"""
    if reader != new and (value or '').startswith('\x01ready:'):
        return [value[1:]]
    m = re.match(r'(.*) effect(\d+) (.*)', value or '')
    if m and int(m.group(2)) >= effects[reader]:
        return [f'{m.group(1)} effect{e} {m.group(3)}' for e in ([0, effects[reader] - 1] if name.startswith('scene/') else [effects[reader] - 1])]
    return [value]


def same(step, writer, reader, wrote, read):
    """What `writer` had is what `reader` reads, for the kinds both know"""
    global checks
    both = wrote[0] & read[0]
    kind = lambda name: name.split('/')[0]
    for name in sorted(set(wrote[1]) | set(read[1])):
        if kind(name) not in both:
            continue
        # (a scene's parts are looked at only where both know the kind of the part)
        parts = name.split('/')
        if parts[0] == 'scene' and len(parts) > 3 and parts[2] not in both:
            continue
        checks += 1
        a, b = wrote[1].get(name), read[1].get(name)
        if a == b:
            continue
        if b in expected(name, a, reader):
            known.setdefault(f'{reader} takes a rule on a ready-made scene for one on a scene that is not there' if '\x01' in a else
                             f'{reader} shows an effect it does not know as another one of its own', set()).add(name)
        elif a in expected(name, b, writer):
            known.setdefault(f'{writer} showed what it does not know as another one, and it is itself again in the new version', set()).add(name)
        elif name == 'group-look/smart' and None in (a, b):
            known.setdefault('earlier versions know no smart lights, and keep their look', set()).add(name)
        else:
            problems.append(f'{step}: {name}: {writer} has {a!r}, {reader} reads {b!r}')


def kept(step, before, after, may_change=lambda name: False):
    """Every stored value is still there, and unchanged"""
    global checks
    for name, value in before.items():
        checks += 1
        if after.get(name) != value and not may_change(name):
            problems.append(f'{step}: {name} was {value[:60]}, is {str(after.get(name))[:60]}')


def moved(state):
    """What a settings file is to bring: all but the kinds that belong to this PC"""
    return state[0] - {'here'}, state[1]


def unknown(version, hive, names):
    """Values as a later version might add: at every level, of every type"""
    for key, name in names:
        for kind, value in (('dword', '7'), ('sz', 'made up'), ('binary', 'bytes')):
            run(version, hive, 'put', key, f'{name} {kind}', kind, value)


effect_count(new, tree)
invented = [('', 'NotYetInvented'), ('\\Lighting', 'NotYetInvented'), ('\\Lighting\\Groups', 'not-yet-invented'),
            ('\\Lighting\\NotYetInvented', 'value'), ('\\NotYetInvented', 'value')]
# What reading alone may write: the mark of the layout these settings are in
layout = lambda name: name == '\\Lighting\\Scheme'

for old in tags:
    effect_count(old, os.path.join(work, old + '-src'))
    h = 'hive'
    for f in os.listdir(hives):
        if f.startswith(h):
            os.remove(os.path.join(hives, f))
    run(old, h, 'fill')
    # What this PC's hardware answered and its monitors: caches, kept at least. And the keyboard's
    # look noted as taken from its own brightness keys (stored only by the devices' drivers)
    for args in (('\\Lighting', 'AdoptedGroups', 'dword', '0x40'), ('\\Lighting\\Razer', '0123', 'dword', '3'), ('\\Lighting\\Stats', 'Day', 'sz', '2026-01-02'),
                 ('\\Brightness', 'AnsweringMonitors', 'dword', '1')):
        run(old, h, 'put', *args)
    a, r = dump(old, h), raw(old, h)
    run(new, h, 'load')
    b = dump(new, h)
    same(f'{old} to new', old, new, a, b)
    # (the one option for lights out is two now: both as it was)
    checks += 1
    if b[1].get('later/MonitorDark') != a[1]['program/AutoDark']:
        problems.append(f"{old} to new: lights out while the monitors are off is {b[1].get('later/MonitorDark')}, the old option was {a[1]['program/AutoDark']}")
    kept(f'{old} to new', r, raw(new, h), layout)

    # A file from the old version
    export = os.path.join(hives, old + '.txt')
    run(old, h, 'export', export)
    code, said = run(new, 'imported-' + old, 'import', export, fails=True)
    if code:
        problems.append(f"the old version's settings file ({old}): {said}")
    else:
        same(f"{old}'s settings file", old, new, a, dump(new, 'imported-' + old))

    # The new version changes everything, then the old one is installed again
    run(new, h, 'change')
    unknown(new, h, invented)
    c, r = dump(new, h), raw(new, h)
    run(old, h, 'load')
    same(f'new back to {old}', new, old, c, dump(old, h))
    kept(f'new back to {old}', r, raw(old, h), layout)

    export = os.path.join(hives, 'new.txt')
    run(new, h, 'export', export)
    code, said = run(old, 'back-' + old, 'import', export, fails=True)
    if code:
        problems.append(f"the new version's settings file in {old}: {said}")
    else:
        same(f"the new version's settings file in {old}", new, old, c, dump(old, 'back-' + old))

    # The same file in the new version, and one the old version writes with the new settings still there:
    # on another PC, and on this one, which keeps what no file brings
    text = open(export, encoding='utf-8').read()
    for name in ('SmartKeys', 'SmartBefore', '[Brightness', 'Lighting\\Razer', 'Lighting\\Stats'):
        checks += 1
        if name in text:
            problems.append(f"the new version's settings file has {name}")
    by_old = os.path.join(hives, 'by-old.txt')
    run(old, h, 'export', by_old)
    for what, file in (("the new version's settings file", export), (f"a settings file {old} wrote after the new version", by_old)):
        code, said = run(new, 'elsewhere-' + old, 'import', file, fails=True)
        if code:
            problems.append(f'{what}, read by the new version: {said.strip()}')
            continue
        same(what, new, new, moved(c), dump(new, 'elsewhere-' + old))
        checks += 1
        if any(n.startswith(('\\Lighting\\Smart', '\\Brightness')) and not n.startswith('\\Lighting\\SmartLights') for n in raw(new, 'elsewhere-' + old)):
            problems.append(f'{what} brings what belongs to the other PC')
        copy(h, 'here')
        run(new, 'here', 'import', file)
        same(what + ', on the same PC', new, new, c, dump(new, 'here'))
        for f in os.listdir(hives):
            if f.startswith(('here', 'elsewhere')):
                os.remove(os.path.join(hives, f))

    # ... and forward again, first untouched, then with changes made in the old version
    run(new, h, 'load')
    same(f'new, {old}, new', new, new, c, dump(new, h))
    kept(f'new, {old}, new', r, raw(new, h), layout)
    run(old, h, 'fill')
    d, after = dump(old, h), raw(old, h)
    e = dump(new, h)
    same(f'changed in {old}, then new', old, new, d, e)
    only_new = {n: v for n, v in r.items() if 'NotYetInvented' in n or 'not-yet-invented' in n}
    kept(f'changed in {old}, then new', only_new, after)
    gone = sorted(set(r) - set(after))
    if gone:
        known.setdefault(f'{old} deleted when its user changed the same thing', set()).update(gone)

# Scenes whose names differ in the case of an accented or Cyrillic letter only
checks += 1
said = run(new, 'scenes', 'scenes').replace('\r', '')
if said != '1 1 [evening][\u00fcber Nacht]\n1 1 [evening][\u043d\u043e\u0447\u044c]\n0 [evening][\u043d\u043e\u0447\u044c]\n':
    problems.append(f'renamed scenes: {said!r}')

# Real imports, one after another and cut off anywhere: what was there before is never lost
local = os.path.join(hives, 'local', 'Lightswitch')
backup = os.path.join(local, 'Settings before import.txt')
os.makedirs(local, exist_ok=True)


def backups():
    return {f for f in os.listdir(local) if f.startswith('Settings before import')}


def settings_of(hive):
    file = os.path.join(hives, 'as-file.txt')
    run(new, hive, 'export', file)
    return open(file, encoding='utf-8').read()


for f in backups():
    os.remove(os.path.join(local, f))
run(new, 'mine', 'fill')
run(new, 'theirs', 'change')
mine, theirs = settings_of('mine'), settings_of('theirs')
files = {name: os.path.join(hives, name + '.txt') for name in ('theirs', 'third')}
run(new, 'theirs', 'export', files['theirs'])
run(new, 'empty', 'export', files['third'])
checks += 5
if mine == theirs:
    problems.append('the import test has nothing to tell apart')
run(new, 'mine', 'import-real', files['theirs'])
if settings_of('mine') != theirs or open(backup, encoding='utf-8').read() != mine:
    problems.append('an import: the file\'s settings, and the earlier ones in the backup')
run(new, 'mine', 'import-real', files['third'])
if open(backup, encoding='utf-8').read() != theirs or len(backups()) != 2 or mine not in [open(os.path.join(local, f), encoding='utf-8').read() for f in backups()]:
    problems.append('a second import keeps the backup of the first')
first = next(os.path.join(local, f) for f in backups() if open(os.path.join(local, f), encoding='utf-8').read() == mine)
run(new, 'mine', 'import-real', first)
if settings_of('mine') != mine:
    problems.append('back from the first backup')
if run(new, 'mine', 'start'):
    problems.append('a start after a whole import says something')

cut = 0
while True:
    code, said = run(new, 'mine', 'import-real', files['theirs'], fails=True, LS_CUT=str(cut))
    if code == 0:
        break
    checks += 2
    if code != 99 or 'interrupted' not in run(new, 'mine', 'start') or settings_of('mine') != mine:
        problems.append(f'an import cut off after {cut} keys: the settings from before are not back')
        break
    if run(new, 'mine', 'start'):
        problems.append('the start after that says it again')
    cut += 1
checks += 1
if cut < 5:
    problems.append(f'imports were cut off at {cut} places only')
if any('under way' in f for f in os.listdir(local)):
    problems.append('a whole import leaves its mark')

# Value names in the new version's source that this test never stored: for a person to look at
names = set()
for folder, _, files in os.walk(os.path.join(tree, 'Lightswitch')):
    for f in files:
        if f.endswith(('.cpp', '.hpp')):
            text = open(os.path.join(folder, f), encoding='utf-8').read()
            if 'UserHive()' in text or 'settings_key' in text:
                names |= set(re.findall(r'(?:Write|RegSet)\w*\([^;"]*?L?"([A-Z][A-Za-z]{3,30})"', text))
for f in os.listdir(hives):
    if f.startswith('hive'):
        os.remove(os.path.join(hives, f))
run(new, 'hive', 'fill')
stored = {n.rsplit('\\', 1)[1] for n in raw(new, 'hive')}
left = sorted(names - stored)

for reason, where in known.items():
    print(f'Known: {reason} ({len(where)}): {", ".join(sorted(where)[:6])}{" ..." if len(where) > 6 else ""}')
print(f'Names in the source this test stored nothing under: {", ".join(left)}')
for p in problems:
    print('NOT AS EXPECTED: ' + p)
print(f'{checks} checks, {len(problems)} not as expected ({", ".join(tags)} and {new})')
sys.exit(1 if problems else 0)
