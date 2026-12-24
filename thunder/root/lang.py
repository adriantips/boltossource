#!/usr/bin/python3
# Our own little gettext. lang.py find ROOT: everything that needs translating. lang.py build LANGDIR FILES..: .po to .mo, and the menu entries get their other names.
import glob, os, re, struct, sys
C = r'"((?:[^"\\]|\\.)*)"'
def un(s): return re.sub(r'\\(.)', lambda m: {'n': '\n', 't': '\t', '4': '\4'}.get(m[1], m[1]), s)
def q(s): return '"' + s.replace('\\', '\\\\').replace('"', '\\"').replace('\n', '\\n').replace('\t', '\\t').replace('\4', '\\4') + '"'
def find(root):
    # C and Python say _("..") or N_(".."), menu entries have Name and Comment, the catalogue has about
    out = {}
    def add(s, f):
        if s and re.search(r'[^\W\d_]', s): out.setdefault(s, set()).add(f)
    for f in sorted(glob.glob(root + '/shell/**/*.[ch]', recursive=True)):
        for m in re.finditer(r'\bngettext\(\s*' + C + r'\s*,\s*' + C, open(f, encoding='utf8').read()): add(un(m[1]) + '\0' + un(m[2]), os.path.relpath(f, root + '/shell'))
        for m in re.finditer(r'\bN?_\(\s*((?:' + C + r'\s*)+)\)', open(f, encoding='utf8').read()): add(''.join(un(x) for x in re.findall(C, m[1])), os.path.relpath(f, root + '/shell'))
    for f in [root + '/root/files/usr/lib/thunder/' + x for x in ('pkg', 'shop.py', 'release.py', 'install', 'update', 'print', 'admin')] + [root + '/root/files/usr/bin/thunder', root + '/root/extras/weather/usr/lib/thunder/weather.py']:
        if os.path.exists(f):
            for m in re.finditer(r"\b(?:N?_|tr)\(\s*(?:'((?:[^'\\]|\\.)*)'|" + C + r')\s*\)', open(f, encoding='utf8').read()): add(un(m[1] if m[1] is not None else m[2]), os.path.basename(f))
    # These say it in plain English, and whoever shows it looks it up
    t = open(root + '/user/thunder-init.c', encoding='utf8').read()
    for m in re.finditer(r'\bnews\(' + C + r', ' + C + r', (?:' + C + ')?|l = ' + C + r';', t): add(un(m[2] or m[4] or ''), 'init'); add(un(m[3] or ''), 'init')
    for l in re.findall(r'.*\bnews\(".*', t):              # it picks between two of them now and then
        for x in re.findall(C, re.sub(r'\b(?:say|busy|fsck|JOB)\((?:[^()"]|' + C + r')*\)', '', l)): add(un(x[0] if isinstance(x, tuple) else x) if re.match(r"[A-Z][a-z']+ .* .*\.", x[0] if isinstance(x, tuple) else x) else '', 'init')
    for f in [root + '/root/files/usr/lib/thunder/' + x for x in ('vpn', 'opsec')] + sorted(glob.glob(root + '/root/files/usr/lib/thunder/get/*')):
        for l in re.findall(r'\bno(?:\(| )(.*)|echo "(?:\d+|fail) ([^"$]+)"', open(f, encoding='utf8').read()):
            for m in re.finditer(C + r"|(?<!\w)'((?:[^'\\]|\\.)*)'", l[0]) if l[0] else []: x = m[1] or m[2] or ''; add(x if re.match(r'(?!Usage|This part)[A-Z].* .*[.?]$', x) else '', os.path.basename(f))
            add(l[1], os.path.basename(f))
    for f in sorted(glob.glob(root + '/root/files/usr/**/applications/*.desktop', recursive=True) + glob.glob(root + '/root/extras/*/usr/share/applications/*.desktop')):
        for m in re.finditer(r'^(?:Name|Comment)=(.*)$', open(f, encoding='utf8').read(), re.M): add(m[1], os.path.basename(f))
    for f in ('win', 'screenshot'):
        for m in re.finditer(r"\$\(t '([^']+)'\)", open(root + '/root/files/usr/lib/thunder/' + f, encoding='utf8').read()): add(m[1], f)
    ini = open(root + '/root/files/usr/share/thunder/apps.ini', encoding='utf8').read()
    for m in re.finditer(r'^about=(.*)$', ini, re.M): add(m[1], 'apps.ini')
    for m in re.finditer(r'^name=(.*)\n(?:(?!\n|\[).*\n)*?(?:pack|words)=yes', ini, re.M): add(m[1], 'apps.ini')
    return out
def po(f):
    d = {}; k = None; v = {}; at = None
    for l in open(f, encoding='utf8').read().split('\n') + ['msgid ""']:
        m = re.match(r'(?:(msgid|msgid_plural|msgstr)(?:\[(\d)\])?)?\s*' + C + r'\s*$', l)
        if not m: continue
        if m[1] == 'msgid':
            if k is not None: d[k] = '\0'.join(v[i] for i in sorted(v)) if all(v.values()) else ''
            k, v, at = un(m[3]), {}, 'k'
        elif m[1] == 'msgid_plural': k += '\0' + un(m[3])
        elif m[1] == 'msgstr': at = int(m[2] or 0); v[at] = un(m[3])
        elif at == 'k': k += un(m[3])
        elif at is not None: v[at] += un(m[3])
    return d
MANY = {'pl': '3; plural=(n==1 ? 0 : n%10>=2 && n%10<=4 && (n%100<10 || n%100>=20) ? 1 : 2)', 'fr': '2; plural=(n > 1)', 'pt_BR': '2; plural=(n > 1)', 'ja': '1; plural=0', 'ko': '1; plural=0', 'zh_CN': '1; plural=0'}
def mo(d, f, l):
    d = {k: v for k, v in d.items() if v}; d[''] = 'Content-Type: text/plain; charset=UTF-8\nContent-Transfer-Encoding: 8bit\nPlural-Forms: nplurals=' + MANY.get(l, '2; plural=(n != 1)') + ';\n'; ks = sorted(d, key=lambda s: s.encode()); n = len(ks); a = [k.encode() for k in ks]; b = [d[k].encode() for k in ks]; at = 28 + 16 * n; t = b''; x = []
    for s in a + b: x.append(struct.pack('<2I', len(s), at + len(t))); t += s + b'\0'
    os.makedirs(os.path.dirname(f), exist_ok=True); open(f, 'wb').write(struct.pack('<7I', 0x950412de, 0, n, 28, 28 + 8 * n, 0, 0) + b''.join(x) + t)
if __name__ == '__main__' and sys.argv[1] == 'build':
    L = {os.path.basename(f)[:-3]: po(f) for f in sorted(glob.glob(sys.argv[2] + '/*.po'))}
    for l, d in L.items(): mo(d, f'{sys.argv[3]}/usr/share/locale/{l}/LC_MESSAGES/thunder.mo', l)
    for r in sys.argv[3:]:
        for f in glob.glob(r + '/**/applications/*.desktop', recursive=True):
            o = []
            for l in open(f, encoding='utf8').read().rstrip('\n').split('\n'):
                o.append(l); k, _, v = l.partition('=')
                if k in ('Name', 'Comment'): o += [f'{k}[{x}]={d[v]}' for x, d in L.items() if d.get(v)]
            open(f, 'w', encoding='utf8').write('\n'.join(o) + '\n')
    print(', '.join(f'{l} {len(d)}' for l, d in L.items()))
elif __name__ == '__main__' and sys.argv[1] == 'find':
    for s, f in find(sys.argv[2]).items(): print(q(s), '\t#', ' '.join(sorted(f)))
