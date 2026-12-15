#!/usr/bin/env python3
"""mine_licences.py: every font, symbol set, dataset, piece of ported code and library Atlas carries, each with its
credit and the name of its licence, for About & licences.

    python3 mine_licences.py   # writes app/src/main/res/raw/mine_licences.json

It reads the tables of the modules' LICENSES.md files and adds the libraries of the Gradle catalogue, which carry their
licences with their jars. A table's first column names the thing (a Family column instead in the boards' typefaces,
`| File | Family | Copyright | Licence |`), a Credit column (or else a Copyright column) is its credit, and a Licence
column (or else the last) the licence's name; the other columns (where it is, its source, notes) are for the people
who keep the file. A table whose nearest line above is a marker

    <!-- not on About: why -->

stays off the list: what only the tests read, what the credits card above the list shows already (the providers'),
methods Atlas's own code implements, Atlas's own work. Lines that name the same thing under the same licence are one
line, with each credit they give (a font two modules carry, a family's regular and italic files), in the first card
that shows it (Licences.section in AboutScreen.kt, mirrored by section() below). A card shows the fonts first: the
lines of a table headed Font, or with a Family column.

A tap on a line opens its licence in full. The two tables of `ui/mine/LICENSES.md` marked "the licence texts" and "the
notices" say which: each text once, cut whole from the file that holds it (a copy the repository ships, or one taken
from the licence's publisher into `art/licences/`), with the licence names that open it; and the lines whose own notice
or texts are not their credit and their licence's name. The texts go to `res/raw/mine_licence_texts.json`, read only
when one is opened; the list gets which text each licence name opens (`names`) and each line's notice and texts.

Atlas's own licence opens from the top of the screen (`atlas`): its name with its version words and Atlas's copyright
line, each once in the README's Licence section, which is the one place that states them, and its text, the `gpl-3.0`
row of the texts table, cut from the repository's `LICENSE`, which must be the FSF's text byte for byte (its SHA-256,
GPL_3_SHA256 below). That text goes with one name, GPL_3_NAME: a README that names another stops this script.

The list keeps a hash of each licence file (`made_from`) and of each file a text or notice is taken from
(`texts_from`). MineStateTest hashes them again and fails while the list is behind its files: run this again after
changing one. The README is not among them, as no text is cut from it: MineStateTest reads its Licence section itself
and holds the list's name and copyright line to it, so an edit elsewhere in the README asks for no run. Python 3
standard library only.
"""
import glob
import hashlib
import json
import os
import re

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = HERE
while not os.path.isdir(os.path.join(ROOT, 'app', 'android')):  # the repository's root, in any checkout of it
    ROOT = os.path.dirname(ROOT)
ANDROID = os.path.join(ROOT, 'app', 'android')
OUT = os.path.join(ANDROID, 'app', 'src', 'main', 'res', 'raw', 'mine_licences.json')
TEXTS_OUT = os.path.join(ANDROID, 'app', 'src', 'main', 'res', 'raw', 'mine_licence_texts.json')
TEXTS = os.path.join(HERE, '..', 'LICENSES.md')  # ui/mine/LICENSES.md: the texts and the notices
LICENSE = os.path.join(ROOT, 'LICENSE')
README = os.path.join(ROOT, 'README.md')

# The GNU General Public License, version 3, as the FSF publishes it (https://www.gnu.org/licenses/gpl-3.0.txt, 35,149
# bytes, taken 14 Dec 2026): the repository's LICENSE is that file, byte for byte, with no line of Atlas's in it.
GPL_3_SHA256 = '3972dc9744f6499f0f9b2dbf76696f2ae7ad8af9b23dde66d6af86c9dfb36986'
# The name that goes with that text: the user's licence for Atlas (14 Dec 2026), version 3 only
GPL_3_NAME = 'GNU General Public License, version 3 only'
# Atlas's licence as the README's Licence section names it, its version words with it ("version 3 only")
OWN_LICENCE = re.compile(r'GNU General Public License, version [0-9.]+(?: only| or any later version)')

# The Gradle catalogue's libraries in the APK: name, credit, licence.
LIBRARIES = [
    ('AndroidX', 'The Android Open Source Project', 'Apache License 2.0'),
    ('Jetpack Compose and Material 3', 'The Android Open Source Project', 'Apache License 2.0'),
    ('Kotlin, kotlinx.coroutines and kotlinx.serialization', 'JetBrains s.r.o. and Kotlin Programming Language contributors', 'Apache License 2.0'),
    ('OkHttp and Okio', 'Square, Inc.', 'Apache License 2.0'),
    ('SQLite', 'The SQLite developers', 'Public domain'),
    ('BRouter', 'BRouter contributors', 'MIT License'),
    ('QR Code generator library', 'Project Nayuki', 'MIT License'),
    # The libraries the catalogue's own bring into the APK (reader B, 14 Dec 2026), each credited as its POM names
    # its holder; a notice of their own is in ui/mine/LICENSES.md's notices table where their jar carries one.
    ('Guava, with failureaccess and listenablefuture', 'Google', 'Apache License 2.0'),
    ('Checker Framework qualifiers', 'The Checker Framework developers', 'MIT License'),
    ('FindBugs JSR-305 annotations', 'FindBugs (findbugs.sourceforge.net)', 'Apache License 2.0'),
    ('Error Prone annotations', 'Google LLC', 'Apache License 2.0'),
    ('J2ObjC annotations', 'Google', 'Apache License 2.0'),
    ('JSpecify annotations', 'JSpecify (jspecify.org)', 'Apache License 2.0'),
    ('JetBrains Java Annotations', 'JetBrains', 'Apache License 2.0'),
    # Google Inc.'s protobuf, which the Android Open Source Project packages as androidx.datastore's
    # datastore-preferences-external-protobuf 1.2.1. That jar's LICENSE.txt
    # (META-INF/androidx/datastore/datastore-preferences-external-protobuf/LICENSE.txt, sha256
    # a01b712fbb30f80b86851468b6fa58e80eab68f69f325e88bbc7ddf47cf1b063) has the words of the generic BSD 3-Clause text
    # About opens, but for the list marks, and leaves out the first line of protobuf's own LICENSE, its notice:
    # "Copyright 2008 Google Inc.  All rights reserved." (read on the project's page by App, 15 Dec 2026). Under that
    # line, "the copyright holder" of the third condition is Google Inc., as protobuf's own text names it.
    ('Protocol Buffers, as DataStore carries them', 'Google Inc.', 'BSD 3-Clause License'),
    # MPL 2.0, section 3.2: where the list's source form is, and the licence's address (no MPL text is carried)
    ('Public Suffix List, in OkHttp and Guava', 'Mozilla and the list\'s contributors. Its source form: https://publicsuffix.org. The Mozilla Public License 2.0: https://mozilla.org/MPL/2.0/', 'Mozilla Public License 2.0'),
    ('Rust core and alloc', 'The Rust Project Developers (https://thanks.rust-lang.org)', 'Apache License 2.0 or MIT License'),
    # BRouter's point-in-polygon code (btools/router/OsmNogoPolygon.java): its credit is its notice whole
    ('Point in polygon, in BRouter', 'Copyright 2001 softSurfer, 2012 Dan Sunday, 2018 Norbert Truchsess This code may be freely used and modified for any purpose providing that this copyright notice is included with it. SoftSurfer makes no warranty for this code, and cannot be held liable for any real or imagined damage resulting from its use. Users of this code must verify correctness for their application.', 'softSurfer License'),
]

MARK = re.compile(r'<!--\s*not on About\b')


def clean(cell):
    cell = re.sub(r'\[([^\]]+)\]\([^)]+\)', r'\1', cell)
    return cell.replace('`', '').strip()


def unquote(cell):
    """A credit written in quotes, as the source asks for it ("Slug algorithm by Eric Lengyel"), without them."""
    return cell[1:-1] if len(cell) > 1 and cell[0] == cell[-1] == '"' and '"' not in cell[1:-1] else cell


def section(module):
    """The card of About & licences a line is shown in, as Licences.section in AboutScreen.kt."""
    return {'providers': 0, 'places': 1, 'libraries': 3}.get(module, 2)


def licence_files():
    """The LICENSES.md files the list is made from: a module's, an app screen package's, and the map core's C++ one."""
    return sorted(glob.glob(os.path.join(ANDROID, '*', 'LICENSES.md'))
                  + glob.glob(os.path.join(ANDROID, 'app', 'src', 'main', 'kotlin', 'app', 'atlas', 'ui', '*', 'LICENSES.md'))
                  + glob.glob(os.path.join(ANDROID, 'mapcore', 'cpp', 'LICENSES.md')))


def made_from(path):
    """The hash of a licence file, line ends as \\n: what MineStateTest's sha256 takes of it."""
    with open(path, 'rb') as f:
        return hashlib.sha256(f.read().replace(b'\r\n', b'\n')).hexdigest()


def read(path):
    """A file's text, line ends as \\n."""
    with open(path, encoding='utf-8', newline='') as f:
        return f.read().replace('\r\n', '\n')


def tables(path):
    """(the nearest line above, the rows) of each table of a licence file."""
    out, rows, above = [], None, ''
    for line in read(path).split('\n'):
        if line.startswith('|'):
            if rows is None:
                rows = []
                out.append((above, rows))
            rows.append(line)
        else:
            rows = None
        if line.strip():
            above = line.strip()
    return out


def about_tables(path):
    """The rows of each table of a licence file, but a table marked not to be on About."""
    return [rows for above, rows in tables(path) if not MARK.match(above)]


def records(rows):
    """A table's rows as {heading: cell}, the headings in lower case, the cells cleaned."""
    head, out = None, []
    for line in rows:
        cells = [c.strip() for c in line.strip().strip('|').split('|')]
        if all(re.fullmatch(r':?-{2,}:?', c) for c in cells):
            continue
        if head is None:
            head = [c.lower() for c in cells]
            continue
        out.append({h: clean(cells[i]) if i < len(cells) else '' for i, h in enumerate(head)})
    return out


def marked(path, what):
    """The records of the table of [path] marked "not on About: [what]"."""
    found = [records(rows) for above, rows in tables(path) if MARK.match(above) and what in above]
    if len(found) != 1:
        raise SystemExit('%s has %d tables marked "%s"' % (path, len(found), what))
    return found[0]


def find(lines, cell, after, path):
    """The index of the first line from [after] that is [cell] (a cell ending in … is a line's start)."""
    for i in range(after, len(lines)):
        line = lines[i].strip()
        if line == cell or (cell.endswith('…') and line.startswith(cell[:-1])):
            return i
    raise SystemExit('%s has no line %r' % (path, cell))


def cut(path, start, end):
    """The lines of [path] from the line [start] to the line [end], whole (the first and last line when blank)."""
    lines = read(path).split('\n')
    while lines and not lines[-1].strip():
        lines.pop()
    a = find(lines, start, 0, path) if start else next(i for i, l in enumerate(lines) if l.strip())
    b = find(lines, end, a, path) if end else len(lines) - 1
    return '\n'.join(lines[a:b + 1])


def words(text):
    return re.sub(r'\s+', ' ', text).strip()


def own_licence():
    """Atlas's licence by its name, with its version words, and Atlas's copyright line: each exactly once in the
    README's Licence section (the copyright line a line of its own), the one place that states them."""
    m = re.search(r'^## Licence\n(.*?)(?=^## |\Z)', read(README), re.M | re.S)
    if m is None:
        raise SystemExit('README.md has no "## Licence" section')
    section = m.group(1)
    licence = OWN_LICENCE.findall(words(section))
    notice = [l.strip() for l in section.split('\n') if l.strip().startswith('Copyright')]
    if len(licence) != 1:
        raise SystemExit("README.md's Licence section names Atlas's licence %d times, not once: %s" % (len(licence), licence))
    if len(notice) != 1:
        raise SystemExit("README.md's Licence section has %d lines that start \"Copyright\", not one" % len(notice))
    if licence[0] != GPL_3_NAME:
        raise SystemExit("README.md's Licence section names %r, but LICENSE is the text that goes with %r"
                         % (licence[0], GPL_3_NAME))
    return licence[0], notice[0]


def licence_texts(items):
    """The texts, by id ({title, text}); which text each licence name opens; and the files they are taken from. Each
    line of [items] that has a notice or texts of its own gets them."""
    texts, names, used, files_of = {}, {}, set(), {}
    for r in marked(TEXTS, 'the licence texts'):
        tid, path = r['text'], os.path.join(ANDROID, r['file'])
        if tid in texts:
            raise SystemExit('the licence text %s twice' % tid)
        texts[tid] = {'title': r['title'], 'text': cut(path, r['from'], r['to'])}
        files_of[tid] = path
        used.add(path)
        for name in filter(None, (n.strip() for n in r['licences'].split(';'))):
            if names.setdefault(name, tid) != tid:
                raise SystemExit('the licence %s opens %s and %s' % (name, names[name], tid))
    by_what = {i['what']: i for i in items}
    for r in marked(TEXTS, 'the notices'):
        item = by_what.get(r['what'])
        if item is None:
            raise SystemExit('the notice of %s, which About does not list' % r['what'])
        paths = [os.path.join(ANDROID, p.strip()) for p in r['taken from'].split(';') if p.strip()]
        used.update(paths)
        held = ' '.join(words(read(p)) for p in paths)
        notice = [l.strip() for l in r['notice'].split('<br>') if l.strip()]
        for line in notice:
            if words(line) not in held:
                raise SystemExit('the notice of %s: %r is in none of %s' % (r['what'], line, r['taken from']))
        if notice:
            item['notice'] = '\n'.join(notice)
        own = [t.strip() for t in r['texts'].split(';') if t.strip()]
        for t in own:
            if t not in texts:
                raise SystemExit('the notice of %s names the text %s, which the texts table lacks' % (r['what'], t))
        if own:
            item['texts'] = own
    # Atlas's own licence: its name and copyright line from the README, its text the repository's LICENSE
    if made_from(LICENSE) != GPL_3_SHA256:
        raise SystemExit("LICENSE is not the FSF's text of the GNU General Public License, version 3, byte for byte")
    if 'gpl-3.0' not in files_of or not os.path.samefile(files_of['gpl-3.0'], LICENSE):
        raise SystemExit("the texts table's gpl-3.0 row is to be cut from the repository's LICENSE")
    licence, notice = own_licence()  # read, not hashed: MineStateTest reads the README's Licence section itself
    atlas = {'notice': notice, 'licence': licence, 'texts': ['gpl-3.0']}
    files = {os.path.relpath(p, ANDROID).replace(os.sep, '/'): made_from(p) for p in sorted(used)}
    return texts, names, files, atlas


def lines_of(path, module):
    found = []
    for rows in about_tables(path):
        head = None
        for line in rows:
            cells = [c.strip() for c in line.strip().strip('|').split('|')]
            if all(re.fullmatch(r':?-{2,}:?', c) for c in cells):
                continue
            if head is None:
                head = [c.lower() for c in cells]
                font = head[0] == 'font' or 'family' in head
                continue
            what_col = next((i for i, h in enumerate(head) if h == 'family'), 0)
            licence_col = next((i for i, h in enumerate(head) if h.startswith('licence') or h.startswith('license')), len(cells) - 1)
            credit_col = next((i for i, h in enumerate(head) if h.startswith('credit')), None)
            copyright_col = next((i for i, h in enumerate(head) if h == 'copyright'), None)
            entry = {'module': module, 'what': clean(cells[what_col]), 'licence': clean(cells[licence_col]), 'font': font}
            if credit_col is not None and credit_col < len(cells):
                credit = unquote(clean(cells[credit_col]))
            elif copyright_col is not None and copyright_col < len(cells):
                credit = clean(cells[copyright_col])  # as the font carries it, its quotes too
            else:
                credit = ''
            if credit:
                entry['credit'] = credit
            found.append(entry)
    return found


def once(found):
    """One line for each thing under each licence: the first of its lines in the lowest card, with every credit its
    lines give, in their order; the fonts before the rest."""
    first, credits = {}, {}
    for e in found:
        key = (e['what'], e['licence'])
        if key not in first or section(e['module']) < section(first[key]['module']):
            first[key] = e
        given = credits.setdefault(key, [])
        if e.get('credit') and e['credit'] not in given:
            given.append(e['credit'])
    out = []
    for e in found:
        key = (e['what'], e['licence'])
        if first[key] is e:
            line = {'module': e['module'], 'what': e['what'], 'licence': e['licence']}
            if credits[key]:
                line['credit'] = '\n'.join(credits[key])
            out.append((not e.get('font'), len(out), line))
    return [line for _, _, line in sorted(out)]


def main():
    found = []
    hashes = {}
    paths = licence_files()
    for p in paths:
        rel = os.path.relpath(p, ANDROID)
        module = rel.split(os.sep)[0] if '/ui/' not in rel.replace(os.sep, '/') else 'app ' + rel.split(os.sep)[-2]
        found += lines_of(p, module)
        hashes[rel.replace(os.sep, '/')] = made_from(p)
    for what, credit, lic in LIBRARIES:
        found.append({'module': 'libraries', 'what': what, 'licence': lic, 'credit': credit})
    items = once(found)
    texts, names, texts_from, atlas = licence_texts(items)
    os.makedirs(os.path.dirname(OUT), exist_ok=True)
    with open(OUT, 'w', encoding='utf-8') as f:
        json.dump({'items': items, 'names': names, 'atlas': atlas, 'made_from': hashes, 'texts_from': texts_from}, f,
                  ensure_ascii=False, separators=(',', ':'))
        f.write('\n')
    with open(TEXTS_OUT, 'w', encoding='utf-8') as f:
        json.dump({'texts': texts}, f, ensure_ascii=False, separators=(',', ':'))
        f.write('\n')
    print(len(items), 'licence lines from', len(paths), 'files;', len(texts), 'licence texts,',
          sum(len(t['text'].encode('utf-8')) for t in texts.values()), 'bytes')


if __name__ == '__main__':
    main()
