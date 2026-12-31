"""The updater of the starter against a server on this PC: the signed list first, GitHub second, else start with what is there.

    python tests/test_updates.py [case ...]        needs a dev build (build.ps1 without -Release): only that takes test addresses

The real starter on tiny made-up game data. Every case has its own folder, profile and TEMP. No window, no game, no internet."""
import concurrent.futures as cf, glob, hashlib, http.server, json, os, secrets, shutil, subprocess, sys, threading, time
from datetime import datetime, timedelta, timezone

HERE = os.path.dirname(os.path.abspath(__file__))
BUILD = os.path.abspath(HERE + r'\..\..\work\build')
ROOT = BUILD + r'\updates-test'
REPO, NEW = 'half-life-online', '9.9.9'
STARTER, MOD = f'half-life-repack-stub-{NEW}.exe', f'half-life-online-{NEW}.zip'
CLOSED = 'http://127.0.0.1:9'       # nobody listens there


# ---------------------------------------------------------------- a throw-away key: ECDSA P-256 over SHA-256
P = 2**256 - 2**224 + 2**192 + 2**96 - 1
N = 0xffffffff00000000ffffffffffffffffbce6faada7179e84f3b9cac2fc632551
G = (0x6b17d1f2e12c4247f8bce6e563a440f277037d812deb33a0f4a13945d898c296, 0x4fe342e2fe1a7f9b8ee7eb4a7c0f9e162bce33576b315ececbb6406837bf51f5)

def add(a, b):
    if not a or not b: return a or b
    if a[0] == b[0] and (a[1] + b[1]) % P == 0: return None
    m = (3 * (a[0]**2 - 1) * pow(2 * a[1], -1, P) if a == b else (b[1] - a[1]) * pow(b[0] - a[0], -1, P)) % P      # a = -3
    x = (m * m - a[0] - b[0]) % P; return x, (m * (a[0] - x) - a[1]) % P
def times(k, a):
    r = None
    while k:
        if k & 1: r = add(r, a)
        a = add(a, a); k >>= 1
    return r
SECRET = secrets.randbelow(N - 1) + 1
KEY = '%064x%064x' % times(SECRET, G)
def signed(data):
    k = secrets.randbelow(N - 1) + 1; r = times(k, G)[0] % N
    s = pow(k, -1, N) * (int.from_bytes(hashlib.sha256(data).digest(), 'big') + r * SECRET) % N
    return b'updates 1 %064x%064x\n' % (r, s) + data


# ---------------------------------------------------------------- the server: /<case>/list/... and /<case>/github/...
class Case:
    """listed / github: the version there, None = nobody answers. how: silent = takes the connection, never answers; drip = a byte a second."""
    def __init__(self, name, listed=NEW, github=NEW, serial=7, checked=0, bad_signature=False, spoil=None, half=None, how=None, silent=(), before=None):
        self.__dict__.update({k: v for k, v in locals().items() if k != 'self'}); self.asked = []

    def list(self):
        def rel(v): return {'version': v, 'tag': 'v' + v, 'time': '2026-01-01T00:00:00Z', 'pre': False, 'notes': 'a "test"',
                            'assets': [{'name': n, 'size': len(b), 'sha256': hashlib.sha256(b).hexdigest()} for n, b in ASSETS.items()]}
        when = (datetime.now(timezone.utc) - timedelta(days=self.checked)).strftime('%Y-%m-%dT%H:%M:%SZ')
        raw = signed(json.dumps({'format': 1, 'serial': self.serial, 'repos': {REPO: {'latest': self.listed, 'checked': when, 'more': False, 'releases': [rel(self.listed)]}}}).encode())
        return raw.replace(b'"serial"', b'"seriaI"') if self.bad_signature else raw

    def answer(self, path):
        where, _, name = path.partition('/'); last = name.rsplit('/', 1)[-1]
        if where == 'list' and self.listed:
            if name == 'list.json': return self.list()
            if name == f'r/{REPO}/{self.listed}/{last}' and last in ASSETS:
                b = ASSETS[last]
                if last == self.spoil: b = b[:-1] + bytes([b[-1] ^ 1])
                return b[:len(b) // 2] if last == self.half else b
        if where == 'github' and self.github:
            if name == f'repos/patatties/{REPO}/releases/latest':
                return json.dumps({'tag_name': 'v' + self.github, 'prerelease': False, 'assets': [{'name': n, 'browser_download_url': f'{GITHUB}/{self.name}/github/files/{n}'} for n in ASSETS]}).encode()
            if name.startswith('files/') and last in ASSETS: return ASSETS[last]
        return None


class Handler(http.server.BaseHTTPRequestHandler):
    def log_message(self, *a): pass
    def do_GET(self):
        name, _, path = self.path[1:].partition('/'); c = CASES[name]; c.asked.append(path); where = path.partition('/')[0]
        if where in c.silent or (path != 'list/list.json' and where + '-files' in c.silent):
            if c.how == 'drip':
                self.send_response(200); self.send_header('Content-Length', '5000'); self.end_headers()
                try:
                    while True: self.wfile.write(b'u'); self.wfile.flush(); time.sleep(1)
                except OSError: return
            time.sleep(40); return
        b = c.answer(path)
        self.send_response(200 if b is not None else 404); self.send_header('Content-Length', str(len(b or b''))); self.end_headers(); self.wfile.write(b or b'')


def install():
    """The starter and a .dat with mod version 0.0.1, as a player has them."""
    names = {'hl.exe': b'made-up' * 99, 'hw.dll': b'engine' * 50, r'valve\dlls\hl.dll': b'server' * 40, r'valve\pak0.pak': bytes(range(256)) * 64, r'valve\resource\GameMenu.res': b'"GameMenu"\n{\n}\n'}
    for rel, b in names.items(): p = os.path.join(ROOT, 'vanilla', rel); os.makedirs(os.path.dirname(p), exist_ok=True); open(p, 'wb').write(b)
    open(ROOT + r'\files.txt', 'w').write('\n'.join(names))
    subprocess.run([BUILD + r'\hlrepack.exe', 'exe', STUB, ZIP, '0.0.1', ROOT + r'\vanilla', ROOT + r'\files.txt', 'made-up', ROOT + r'\whole'], check=True, capture_output=True, creationflags=0x08000000)
    return open(ROOT + r'\whole', 'rb').read()

def version(dat): return open(dat, 'rb').read()[-512:][113:161].split(b'\0')[0].decode()     # mod_version in the trailer

def run(c, *more):
    base = os.path.join(ROOT, c.name); game, home = base + r'\game', base + r'\home'; fresh = not os.path.exists(game)
    for d in (game, home + r'\Documents', home + r'\AppData\Local', base + r'\temp'): os.makedirs(d, exist_ok=True)
    if fresh: shutil.copy(STUB, game + r'\Half-Life.exe'); open(game + r'\Half-Life.dat', 'wb').write(WHOLE)
    e = {k: v for k, v in os.environ.items() if not k.startswith('HLMOD_')}
    e.update(USERPROFILE=home, LOCALAPPDATA=home + r'\AppData\Local', TEMP=base + r'\temp', TMP=base + r'\temp', HLMOD_UPDATE_API=f'{GITHUB}/{c.name}/github' if c.github or 'github' in c.silent else CLOSED,
             HLMOD_TEST_UPDATES=(f'{URL}/{c.name}/list' if c.listed or 'list' in c.silent else CLOSED) + '/', HLMOD_TEST_UPDATES_KEY=KEY,
             HLMOD_TEST_UPDATES_GITHUB=f'{GITHUB}/{c.name}/github/files/' if c.github or 'github' in c.silent else CLOSED + '/')
    log = home + r'\Documents\My Games\Half-Life-test\logs\stub.log'; at = os.path.getsize(log) if os.path.exists(log) else 0
    t = time.time(); r = subprocess.run([game + r'\Half-Life.exe', '--test', '--extract-only', *more], env=e, cwd=game, timeout=90, creationflags=0x08000000); t = time.time() - t
    text = open(log, 'rb').read()[at:].decode('utf-8', 'replace')
    return r.returncode, version(game + r'\Half-Life.dat'), t, text


# name: (case, version afterwards, what has to be in the log, what must not be asked)
def table():
    t = [(Case('list-only', github=None), NEW, "SHA-256 is right", 'github'),
         (Case('list-and-github'), NEW, "SHA-256 is right", 'github'),
         (Case('github-only', listed=None), NEW, 'updates: no list', None),
         (Case('neither', listed=None, github=None), '0.0.1', 'no answer from the update list or GitHub', None),
         (Case('wrong-signature', bad_signature=True), NEW, 'its signature is wrong', 'list/r/'),
         (Case('wrong-signature-alone', bad_signature=True, github=None), '0.0.1', 'its signature is wrong', 'list/r/'),
         (Case('wrong-file', spoil=MOD), NEW, 'GitHub is next', None),
         (Case('wrong-file-alone', spoil=MOD, github=None), '0.0.1', 'GitHub is next', None),
         (Case('wrong-starter-alone', spoil=STARTER, github=None), '0.0.1', 'NOT installing', None),
         (Case('half-file', half=STARTER), NEW, 'GitHub is next', None),
         (Case('lower-serial', before=9), NEW, 'serial 7 is older than 9', 'list/r/'),
         (Case('list-up-to-date', listed='0.0.1', github=None), '0.0.1', 'up to date', None),
         (Case('github-newer', listed='0.0.1', checked=2), NEW, f'GitHub has {NEW}, the list 0.0.1', 'list/r/'),
         (Case('github-newer-same-day', listed='0.0.1'), '0.0.1', 'up to date', 'github'),
         (Case('both-silent', silent=('list', 'github'), how='silent'), '0.0.1', 'no answer from the update list or GitHub', None),
         (Case('both-drip', silent=('list', 'github'), how='drip'), '0.0.1', 'no answer from the update list or GitHub', None),
         (Case('list-silent', silent=('list',), how='silent'), NEW, 'updates: no list', None),
         (Case('files-silent', silent=('list-files', 'github'), how='silent'), '0.0.1', 'GitHub is next', None)]
    return {c.name: (c, *x) for c, *x in t}

def check(name):
    c, want, line, never = TABLE[name]; bad = []
    if c.before:            # an earlier start saw a list with a higher number
        now = c.serial; c.serial, c.listed, was = c.before, '0.0.1', c.listed; run(c); c.serial, c.listed = now, was; c.asked.clear()
        f = os.path.join(ROOT, c.name, r'home\Documents\My Games\Half-Life-test\cache\updates-list.json'); os.utime(f, (time.time() - 3600,) * 2)
    code, ver, t, text = run(c); game = os.path.join(ROOT, name, 'game')
    if code: bad.append(f'exit code {code}')
    if ver != want: bad.append(f'version {ver}, not {want}')
    if line not in text: bad.append(f'"{line}" is not in the log')
    if never and any(a.startswith(never) for a in c.asked): bad.append(f'asked {never}')
    if t > 11: bad.append(f'{t:.1f} s')
    if want == NEW and open(game + r'\Half-Life.exe', 'rb').read() != ASSETS[STARTER]: bad.append('the exe is not the starter of the release')
    if [n for n in os.listdir(game) if n.endswith('.new')]: bad.append('files left behind')
    if want == NEW and not bad:         # a second start changes nothing
        n = len(c.asked); code, ver, _, more = run(c); got = [a for a in c.asked[n:] if '/r/' in a or '/files/' in a]
        if code or ver != NEW or got or 'up to date' not in more: bad.append(f'second start: exit code {code}, version {ver}, fetched {got}')
    return name, t, bad, text

if __name__ == '__main__':
    STUB = max(glob.glob(BUILD + r'\out\half-life-repack-stub-*-dev-*.exe'), key=os.path.getmtime); ZIP = STUB.replace('half-life-repack-stub-', 'half-life-online-')[:-3] + 'zip'
    shutil.rmtree(ROOT, ignore_errors=True); os.makedirs(ROOT); WHOLE = install()
    starter = open(STUB, 'rb').read() + b'new'          # another file than the installed one, so that a swap shows
    ASSETS = {STARTER: starter, MOD: open(ZIP, 'rb').read()}
    ASSETS['checksums.txt'] = ''.join(f'{hashlib.sha256(b).hexdigest()}  {n}\n' for n, b in ASSETS.items()).encode()
    TABLE = table(); CASES = {n: v[0] for n, v in TABLE.items()}; wrong = 0
    def serve():
        srv = http.server.ThreadingHTTPServer(('127.0.0.1', 0), Handler); srv.daemon_threads = True
        threading.Thread(target=srv.serve_forever, daemon=True).start(); return f'http://127.0.0.1:{srv.server_address[1]}'
    URL, GITHUB = serve(), serve()          # two servers: one that is silent says nothing about the other
    with cf.ThreadPoolExecutor(6) as ex:
        for name, t, bad, text in ex.map(check, sys.argv[1:] or TABLE):
            wrong += bool(bad); print(f'{"WRONG" if bad else "ok   "} {name:24} {t:5.1f} s  {"; ".join(bad)}')
            if bad: print(''.join('        ' + l[28:180] + '\n' for l in text.splitlines()))
    print(f'{wrong} WRONG' if wrong else 'ALL RIGHT')
    if not wrong: shutil.rmtree(ROOT, ignore_errors=True)
    sys.exit(bool(wrong))
