#!/usr/bin/env python3
# ThunderOS as a repository of its own: mkthunder.py DIR [COMMIT]. Same commits in, same hashes out, so doing it again only adds what's new.
import os, posixpath, re, subprocess, sys

FIRST = '0303c66a'      # where ThunderOS starts
MOVED = {'thunder/README.md': 'README.md'}
IGNORE = b'/build/\n/test/out/\n*.o\n*.bin\n*.img\n*.log\n__pycache__/\n*.pyc\ninclude/buildid.h\n.DS_Store\n'
LATER = (b'*.ucode', b'*.pnvm')          # only once BoltOS ignores them too, or every hash from before would change
ALWAYS = '''kernel/VERSION mkids.py pci.ids usb.ids test/t_hid.py test/t_hda.py test/host/hid.c test/host/hda.c test/qemu-awkward-usb.patch'''.split()
HERE = os.path.dirname(os.path.abspath(__file__)); DIR = os.path.abspath(sys.argv[1]); ENV = dict(os.environ)


def git(*a, at=HERE, put=None, env={}):
    return subprocess.run(['git', '-C', at, *a], input=put, stdout=subprocess.PIPE, check=True, env={**ENV, **env}).stdout


seen = {}
def text(oid):
    if oid not in seen: seen[oid] = git('cat-file', 'blob', oid).decode('utf-8', 'replace')
    return seen[oid]


def files(c):
    return {p: (m, o) for m, _, o, p in (re.split(r'[ \t]', l, maxsplit=3) for l in git('ls-tree', '-r', '-z', c).decode().split('\0') if l)}


# What the build script takes from BoltOS, and every header that leads to.
def wants(t):
    b = text(t['thunder/build.sh'][1]); s = set(ALWAYS)
    s |= set(re.findall(r'(?<![\w/.])(?:kernel|mm|drivers|libc|net)/\w+\.(?:c|asm)\b', b))
    s |= {posixpath.normpath('drivers/' + f) for f in re.findall(r"^fix\('([^']+)'", b, re.M)}
    if 'thunder/kernel/old.txt' in t: s |= {l for l in text(t['thunder/kernel/old.txt'][1]).split() if re.search(r'\w/\w+\.c$', l)}
    todo = [p for p in t if p in s or re.match(r'thunder/(kernel|drivers|boot|nv|tools)/.*\.[chS]$', p)]
    while todo:
        p = todo.pop()
        if not re.search(r'\.[chS]$', p): continue
        for i in re.findall(r'^\s*#\s*include\s*["<]([^">]+)[">]', text(t[p][1]), re.M):
            for d in (posixpath.dirname(p), 'include', 'drivers'):
                q = posixpath.normpath(posixpath.join(d, i))
                if q in t:
                    if not q.startswith('thunder/') and q not in s: s.add(q); todo.append(q)
                    break
    return {p for p in s if p in t}


if not os.path.exists(DIR): git('init', '-q', '--bare', '-b', 'main', DIR, at='/')
alt = f'{DIR}/objects/info/alternates'
open(alt, 'w').write(os.path.join(HERE, git('rev-parse', '--git-common-dir').decode().strip(), 'objects') + '\n')
def ignore(t):
    had = text(t['.gitignore'][1]).encode().split(b'\n') if '.gitignore' in t else []; b = IGNORE.replace(b'*.img', b'\n'.join([l for l in LATER if l in had] + [b'*.img']))
    if b not in seen: seen[b] = git('hash-object', '-w', '--stdin', at=DIR, put=b).decode().strip()
    return seen[b]


def tree(t, want):
    l = [f'{m} {o}\t{MOVED.get(p, p)}' for p, (m, o) in t.items() if p.startswith('thunder/') or p in want] + [f'100644 {ignore(t)}\t.gitignore']
    x = {'GIT_INDEX_FILE': f'{DIR}/mk.index'}
    if os.path.exists(x['GIT_INDEX_FILE']): os.unlink(x['GIT_INDEX_FILE'])
    git('update-index', '--index-info', at=DIR, put=('\n'.join(l) + '\n').encode(), env=x)
    return git('write-tree', at=DIR, env=x).decode().strip()


def commit(c, tr, up, msg):
    k = ('GIT_AUTHOR_NAME', 'GIT_AUTHOR_EMAIL', 'GIT_AUTHOR_DATE', 'GIT_COMMITTER_NAME', 'GIT_COMMITTER_EMAIL', 'GIT_COMMITTER_DATE')
    who = dict(zip(k, git('log', '-1', '--date=raw', '--format=%an%n%ae%n%ad%n%cn%n%ce%n%cd', c).decode().split('\n')))
    return git('commit-tree', tr, *(['-p', up] if up else []), at=DIR, put=msg, env=who).decode().strip()


top = sys.argv[2] if len(sys.argv) > 2 else 'HEAD'
todo = git('rev-list', '--reverse', f'{FIRST}^..{top}').decode().split()
# Until there's a build script, what the first one wants. Then everything's there before it's needed.
early = wants(files(git('log', '--reverse', '--format=%H', f'{FIRST}^..{top}', '--', 'thunder/build.sh').decode().split()[0]))
base = git('rev-parse', FIRST + '^').decode().strip(); had = tree(files(base), early)
up = commit(base, had, None, f"the parts of boltkernel that ThunderOS stands on\n\nAs they were in boltossource at {base[:12]}, where the older history is.\n".encode()); n = 1
for c in todo:
    t = files(c); tr = tree(t, wants(t) if 'thunder/build.sh' in t else early)
    if tr == had: continue
    up = commit(c, tr, up, git('log', '-1', '--format=%B', c).rstrip(b'\n') + b'\n'); had = tr; n += 1
os.unlink(f'{DIR}/mk.index')
git('update-ref', 'refs/heads/main', up, at=DIR); git('repack', '-a', '-d', '-q', at=DIR); os.unlink(alt)
print(f'{n} commits, {up[:12]}, in {DIR}')
