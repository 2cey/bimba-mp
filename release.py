"""Publishes to github.com/2cey/bimba-mp: the source (one commit per release, without this repository's history)
and a release that the app's version button and new users download from.

    client\\build.bat and fl2025\\client\\build.bat first, everything committed, then:
    py -3.12 release.py --source     pushes only the source, no release
    py -3.12 release.py --experimental [--publish]   the opt-in channel: published even if flagged, never as latest
    py -3.12 release.py              dry run: builds and checks in fl2025/client/out/public, uploads nothing
    py -3.12 release.py --publish    scans every exe and dll on VirusTotal (vt_scan.py), and only if Microsoft passes all
                                     pushes and makes a pre-release, which nobody's version button sees yet
    add --reuse to upload exactly the build the last run made
    add --scanned to make it the latest release, with a link to the setup's scan
"""
import hashlib, io, os, shutil, subprocess, sys, tarfile, tempfile, time, zipfile
import vt_scan

ROOT = os.path.dirname(os.path.abspath(__file__))
FL25 = os.path.join(ROOT, 'fl2025')
OUT = os.path.join(FL25, 'client', 'out', 'public')
REPO = '2cey/bimba-mp'


def run(*args, **kw):
    return subprocess.run(args, check=True, capture_output=True, text=True, cwd=kw.pop('cwd', ROOT), **kw).stdout.strip()


def secrets_of_this_pc():
    """What must never leave: the keys, the webhook, this account's folder and email."""
    found = [run('git', 'config', scope, 'user.email').encode() for scope in ('--global', '--local')]
    home = os.path.basename(os.path.expanduser('~'))
    found += [('Users\\' + home).encode(), ('Users/' + home).encode()]
    for name in ('report-webhook.txt', 'update-signing.key', 'update-cloud.key', 'vt-api.key', 'reports.key'):
        p = os.path.join(FL25, name)
        if os.path.exists(p):
            with open(p, 'rb') as f:
                found.append(f.read().strip())
    return [s for s in found if len(s) >= 8]


def check(folder, secrets):
    for base, _, files in os.walk(folder):
        for f in files:
            path = os.path.join(base, f)
            with open(path, 'rb') as src:
                data = src.read()
            parts = [data]
            if zipfile.is_zipfile(io.BytesIO(data)):          # the zip, and the setup exe with it inside
                with zipfile.ZipFile(io.BytesIO(data)) as z:
                    parts += [z.read(n) for n in z.namelist()]
            for part in parts:
                for s in secrets:
                    if s in part or s.decode('latin1').encode('utf-16-le') in part:
                        sys.exit('STOPPED: private data (%s...) in %s' % (s[:3].decode('latin1'), path))


if run('git', 'status', '--porcelain'):
    sys.exit('Commit first: the published source is HEAD.')
source = os.path.join(OUT, 'source')
shutil.rmtree(source, ignore_errors=True)
with tarfile.open(fileobj=io.BytesIO(subprocess.run(['git', 'archive', 'HEAD'], check=True, capture_output=True, cwd=ROOT).stdout)) as t:
    t.extractall(source, filter='data')

secrets = secrets_of_this_pc()
check(source, secrets + [b"@" + b"gmail.com"])                   # no personal address in the published source


def push_source(message):
    if subprocess.run(['gh', 'repo', 'view', REPO], capture_output=True).returncode:
        run('gh', 'repo', 'create', REPO, '--public', '--description', 'Make music together in FL Studio, live.')
    with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as clone:
        run('git', 'clone', '-q', 'https://github.com/%s.git' % REPO, clone)
        released = run('git', 'log', '-1', '--format=%H', '--grep=^Bimba-Multiplayer [vs]', cwd=clone)
        for entry in os.listdir(clone):
            if entry != '.git':
                p = os.path.join(clone, entry)
                shutil.rmtree(p) if os.path.isdir(p) else os.remove(p)
        shutil.copytree(source, clone, dirs_exist_ok=True)
        who = run('gh', 'api', 'user', '-q', '.login')
        run('git', 'config', 'user.name', who, cwd=clone)          # never a real address in a public commit
        run('git', 'config', 'user.email', '%s+%s@users.noreply.github.com' % (run('gh', 'api', 'user', '-q', '.id'), who), cwd=clone)
        run('git', 'add', '-A', cwd=clone)
        # a merged pull request would be undone here: everything changed there since this script last wrote it must be here too
        if released and '--public-changes-ported' not in sys.argv:
            theirs = set(run('git', 'diff', '--name-only', released, 'HEAD', cwd=clone).splitlines())
            lost = sorted(theirs & set(run('git', 'diff', '--cached', '--name-only', 'HEAD', cwd=clone).splitlines()))
            if lost:
                sys.exit('The public repo has changes this one lacks (a pull request?). Bring them here first, or add '
                         '--public-changes-ported:\n  ' + '\n  '.join(lost))
        if run('git', 'status', '--porcelain', cwd=clone):
            run('git', 'commit', '-q', '-m', message, cwd=clone)
            run('git', 'push', '-q', 'origin', 'HEAD:main', cwd=clone)


if '--source' in sys.argv:                            # the source only: nothing is built or released
    push_source('Bimba-Multiplayer source ' + run('git', 'rev-parse', '--short', 'HEAD'))
    sys.exit('Source published.')
experimental = '--experimental' in sys.argv
if '--reuse' not in sys.argv:
    subprocess.run([sys.executable, '-I', os.path.join(FL25, 'package.py'), '--experimental' if experimental else '--public'],
                   check=True, cwd=FL25)
app = os.path.join(OUT, 'Bimba-Multiplayer')

assets = os.path.join(OUT, 'assets')
shutil.rmtree(assets, ignore_errors=True)
os.makedirs(assets)
with open(os.path.join(app, 'update.manifest'), encoding='ascii') as f:
    lines = f.read().split('\n')
for name in [l[65:] for l in lines[2:] if l] + ['update.manifest', 'update.sig']:
    shutil.copy2(os.path.join(app, name), os.path.join(assets, name.replace('/', '__')))
# a reused folder must be the kind being published: an experimental build must never become the latest release
if experimental != (lines[0] == 'bimba-update 2'):
    sys.exit('STOPPED: the built folder is %san experimental build.' % ('not ' if experimental else ''))
# The installer: for experimental only the first time, until a normal release has the switch.
# BIMBA_SETUP: keep an already released installer as the download (it updates itself from the version button)
shutil.copy2(not experimental and os.environ.get('BIMBA_SETUP') or os.path.join(OUT, 'Bimba-Multiplayer-Setup.exe'),
             os.path.join(assets, 'Bimba-Multiplayer-Setup.exe'))
tag = 'v' + time.strftime('%y.%m.%d.%H%M', time.localtime(int(lines[1].split()[1])))

check(app, secrets)
check(assets, secrets)
files = sorted(os.path.join(assets, f) for f in os.listdir(assets))
print('%s: %d release files, %.0f MB, no private data found' % (tag, len(files), sum(map(os.path.getsize, files)) / 1e6))
def scan_links(paths):
    out = ''
    for f in paths:
        if f.endswith(('.exe', '.dll')):
            with open(f, 'rb') as src:
                out += '\n- [%s](https://www.virustotal.com/gui/file/%s)' % (os.path.basename(f), hashlib.sha256(src.read()).hexdigest())
    return out


if not experimental:
    with open(os.path.join(assets, 'Bimba-Multiplayer-Setup.exe'), 'rb') as f:
        digest = hashlib.sha256(f.read()).hexdigest()
    print('VirusTotal: https://www.virustotal.com/gui/file/' + digest)
if '--publish' not in sys.argv:
    sys.exit(0)
programs = [f for f in files if f.endswith(('.exe', '.dll'))]
if experimental:
    flagged = vt_scan.check(programs, report=True)
    push_source('Bimba-Multiplayer source ' + run('git', 'rev-parse', '--short', 'HEAD'))
    notes = ('**Experimental build %s.** Antivirus may flag it: read '
             '[EXPERIMENTAL.md](https://github.com/%s/blob/main/EXPERIMENTAL.md) first. Only the first time, download '
             '**Bimba-Multiplayer-Setup.exe** below; after that the app updates itself.\n\n'
             'Flagged by Microsoft when published: %s\n\n**VirusTotal scans:**\n%s'
             % (tag, REPO, ', '.join(os.path.basename(f) for f in flagged) or 'none', scan_links(files)))
    if subprocess.run(['gh', 'release', 'view', 'experimental', '--repo', REPO], capture_output=True).returncode:
        run('gh', 'release', 'create', 'experimental', *files, '--repo', REPO, '--title', 'Experimental builds',
            '--prerelease', '--latest=false', '--notes', notes)
    else:
        run('gh', 'release', 'upload', 'experimental', *files, '--repo', REPO, '--clobber')
        run('gh', 'release', 'edit', 'experimental', '--repo', REPO, '--notes', notes)
    sys.exit('https://github.com/%s/releases/tag/experimental' % REPO)
vt_scan.check(programs)                              # nothing Microsoft flags becomes a normal release

push_source('Bimba-Multiplayer ' + tag)
notes = ('New here: download **Bimba-Multiplayer-Setup.exe**. Already have it: press the version button.\n\n'
         'The other files are what that button downloads.\n\nSHA-256 of the setup: `%s`' % digest)
if os.environ.get('BIMBA_SETUP'):
    notes += '\n\nSetup.exe is an earlier installer: after installing, press the version button to get this version.'
if '--scanned' in sys.argv:                           # every program file, not only the setup: see README
    notes += '\n\n**VirusTotal scans** (Microsoft passed every file when published):\n'
    cleared = []
    for f in programs:
        with open(f, 'rb') as src:
            sha = hashlib.sha256(src.read()).hexdigest()
        if sha in vt_scan.CLEARED:
            cleared.append('%s (submission %s)' % (os.path.basename(f), vt_scan.CLEARED[sha]))
    if cleared:
        notes = notes.replace('(Microsoft passed every file when published)', '(see the line below)')
        notes += ('\nMicrosoft\'s analysts reviewed these and removed the detection; VirusTotal may still show its older '
                  'result for them: %s\n' % ', '.join(cleared))
    notes += scan_links(files)
if subprocess.run(['gh', 'release', 'view', tag, '--repo', REPO], capture_output=True).returncode:
    run('gh', 'release', 'create', tag, *files, '--repo', REPO, '--title', 'Bimba-Multiplayer ' + tag,
        '--latest' if '--scanned' in sys.argv else '--prerelease', '--notes', notes)
else:                                                 # --reuse of a released build: its files stay, the text is new
    live = ['--prerelease=false', '--latest'] if '--scanned' in sys.argv else []
    run('gh', 'release', 'edit', tag, '--repo', REPO, '--notes', notes, *live)
print('https://github.com/%s/releases/tag/%s' % (REPO, tag))
