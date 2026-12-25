# What there is to install and what already is. Shared by the "thunder" command and the part of it that runs as root.
import configparser, gettext, json, os, re
INI = '/usr/share/thunder/apps.ini'; KEYS = '/usr/share/thunder/keys'; NOTES = '/var/lib/thunder/apps.json'; FLATS = '/var/lib/flatpak'; BASE = '/usr/share/thunder/base-packages'
PACK = '/usr/share/thunder/extras.tar.xz'; MINE = '/var/lib/thunder/extras'; MISSING = '/var/lib/thunder/missing'
NAME = re.compile(r'[a-z0-9][a-z0-9+.-]*[a-z0-9+.]')         # apt reads a trailing - as "remove" and a * as "all of them", so neither gets through
def tongue():
    l = os.environ.get('LANGUAGE', '').split(':')[0]
    if l: return l
    try: return open('/etc/thunder/language').read().strip()
    except OSError: return ''
_l = tongue(); _t = gettext.translation('thunder', '/usr/share/locale', [_l, _l.split('_')[0]] if _l else ['en'], fallback=True).gettext
def tr(s): return _t(s) if s else s
N_ = lambda s: s
CATS = {'chat': N_('Chat'), 'web': N_('Internet'), 'office': N_('Office'), 'create': N_('Create'), 'media': N_('Music and video'), 'games': N_('Games'), 'dev': N_('Coding'), 'tools': N_('Tools'), 'learn': N_('Learning')}
_c = configparser.ConfigParser(interpolation=None); _c.optionxform = str; _c.read(INI)
REPOS = {s[5:]: dict(_c[s]) for s in _c.sections() if s.startswith('repo:')}
APPS = {s: dict(_c[s], id=s) for s in _c.sections() if not s.startswith('repo:')}
def cards():
    try: return ['nvidia'] if 'nvidia=' in open('/sys/kernel/thunder/display').read() else []
    except OSError: return []
for s in [s for s, a in APPS.items() if a.get('card', 'any') not in ['any', *cards()] and not os.path.exists(a['gives'])]: del APPS[s]        # nothing this PC could use
for a in APPS.values():        # ours are called what they are, in your language
    if 'pack' in a or 'words' in a: a['english'] = a['name']; a['name'] = tr(a['name'])
def server():
    try: return open('/etc/thunder/server').read().strip().rstrip('/')
    except OSError: return 'https://boltos.dev/thunder'
def usb(): return os.path.exists('/etc/thunder/usb')           # the edition that lives on a stick
def notes():
    try: return json.load(open(NOTES))
    except (OSError, ValueError): return {}
def installed():
    r = {}
    try: t = open('/var/lib/dpkg/status', encoding='utf8', errors='replace').read()
    except OSError: return r
    for m in re.finditer(r'^Package: (\S+)\nStatus: \S+ \S+ installed\n(?:.+\n)*?Version: (\S+)', t, re.M): r[m[1]] = m[2]
    return r
def base():
    try: return set(open(BASE).read().split())
    except OSError: return set()
def missing():
    # a stick got a new system, and these were on the old one: apps we know, and packages by their names
    try: m = set(open(MISSING).read().split())
    except OSError: m = set()
    ours = [a for a in APPS.values() if probe(a) in m and 'flat' not in a]; l = [a for i in notes().get('parts', []) if (a := APPS.get(i)) and not has(a, {})]
    return ours + l, sorted(m - {p for a in ours for p in pkgs(a)})
def pkgs(a): return a.get('apt', '').split() or ([a['pkg']] if 'pkg' in a else [])
def probe(a): return a.get('pkg') or (a.get('apt', '').split() or [''])[0]
def opt(a): return '/opt/thunder/' + a['id'] if 'run' in a or a.get('appimage') else None
def has(a, inst, home=None):
    if 'pack' in a: return os.path.exists(f"{MINE}/{a['id']}")
    if 'gives' in a: return os.path.exists(a['gives'])
    if opt(a): return os.path.isdir(opt(a))
    if 'flat' in a: return os.path.exists(f"{FLATS}/app/{a['flat']}/current/active")
    if 'ready' in a: return os.path.exists(os.path.join(home or os.path.expanduser('~'), a['ready']))
    return probe(a) in inst
OWN = os.path.expanduser('~/.local/share/thunder/own')         # AppImages somebody opened, unpacked, one folder each
def entry(f):
    # the few lines of a menu entry anybody cares about
    try: t = open(f, encoding='utf8', errors='replace').read().split('\n[')[0]
    except OSError: return {}
    return dict(re.findall(r'^([A-Za-z-]+)=(.*)$', t, re.M))
def lists(p):
    for x in ('', ':amd64'):
        try: return open(f'/var/lib/dpkg/info/{p}{x}.list').read().split('\n')
        except OSError: pass
    return []
def own(inst):
    # what came out of a file instead of the catalogue: id, name, icon, what it is, its menu entry
    r = []; known = {p for a in APPS.values() for p in pkgs(a)}
    for i in sorted(os.listdir(OWN)) if os.path.isdir(OWN) else (): f = os.path.expanduser(f'~/.local/share/applications/own-{i}.desktop'); d = entry(f); d and r.append(('own-' + i, d.get('Name', i), d.get('Icon', ''), d.get('Comment', ''), f))
    for p in notes().get('files', []):
        if p not in inst or p in known: continue
        l = [f for f in lists(p) if re.fullmatch(r'/usr/share/applications/[^/]+\.desktop', f)]; e = [(f, d) for f in l if (d := entry(f)).get('NoDisplay') != 'true']; f, d = e[0] if e else ('', {}); r.append((p, d.get('Name', p), d.get('Icon', 'package-x-generic'), d.get('Comment', ''), f))
    return r
def source(a): return 'ThunderOS' if 'pack' in a or a.get('parts', '').startswith('$HOME') else 'Debian' if 'apt' in a else 'Flathub' if 'flat' in a else 'the Tor Project' if a.get('get') == 'tor-browser' else 'Mojang' if a.get('get') == 'minecraft' else re.sub(r'^(www|download|updates|repository|packages|dl|vault|launcher-files|cdn|brave-browser-apt-release\.s3)\.', '', re.sub(r'https?://([^/?]+).*', r'\1', REPOS[a['repo']]['url'] if 'repo' in a else a.get('deb') or a.get('tar') or a.get('json') or a.get('parts') or 'https://github.com/')) + ('/' + a['git'] if 'git' in a else '')
def find(q):
    # by id, by name, or by what it's called minus the capitals and spaces
    q = q.strip().lower(); k = re.sub(r'[^a-z0-9]', '', q)
    if q in APPS: return APPS[q]
    for a in APPS.values():
        if q == a['name'].lower() or k and k in [re.sub(r'[^a-z0-9]', '', a.get(x, '').lower()) for x in ('name', 'english', 'pkg')]: return a
