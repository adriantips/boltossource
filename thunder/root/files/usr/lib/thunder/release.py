# Which ThunderOS this is, and which one is out there. Shared by the "thunder" command and "update", the part that runs as root.
import json, os, re, subprocess, tempfile, urllib.request, shop
V = '/var/lib/thunder'; KEY = shop.KEYS + '/update.pem'; STATE = V + '/update'; BAD = V + '/bad'
class Bad(Exception): pass
def now():
    t = open('/usr/lib/os-release').read(); g = lambda k: (re.search(rf'^{k}="?([^"\n]*)', t, re.M) or ['', ''])[1]
    return g('VERSION_ID'), int(g('BUILD_ID') or 0)
def state():
    # "ready 1.2", "trying 1.2", "undo 1.1", or nothing going on
    try: return (open(STATE).read().split() + ['', ''])[:2]
    except OSError: return ['', '']
def get(u, most):
    with urllib.request.urlopen(urllib.request.Request(u, headers={'User-Agent': 'ThunderOS'}), timeout=20) as r: return r.read(most)
def fetch():
    # -> what the newest one says about itself, if we're the ones who said it
    u = shop.server()
    try: a = get(u + '/update.json', 1 << 20); s = get(u + '/update.sig', 4096)
    except OSError: raise Bad(shop.tr("The update server didn't answer."))
    if a[:1] != b'{': raise Bad(shop.tr("The update server didn't answer."))         # a web page, not an update
    with tempfile.TemporaryDirectory() as d:
        for n, b in (('a', a), ('s', s)): open(f'{d}/{n}', 'wb').write(b)
        if subprocess.run(['openssl', 'pkeyutl', '-verify', '-pubin', '-inkey', KEY, '-rawin', '-in', d + '/a', '-sigfile', d + '/s'], capture_output=True).returncode: raise Bad(shop.tr("That update isn't signed by the people who make ThunderOS, so it was left alone."))
    try: m = json.loads(a); m['build'] = int(m['build']); m['size'] = int(m['size']); m['room'] = int(m['room']); str(m['version'])
    except (ValueError, KeyError, TypeError): raise Bad(shop.tr("The update server didn't answer."))
    n = m.get('notes', ''); l = shop._l; m['notes'] = n if isinstance(n, str) else n.get(l) or n.get(l.split('_')[0]) or n.get('en', ''); m['url'] = f"{u}/{os.path.basename(m['file'])}"; return m
def newer(m): return m['build'] > now()[1]
def bad():
    try: return open(BAD).read().split()
    except OSError: return []
