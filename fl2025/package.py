# Makes client/out/Bimba-Multiplayer/ (the folder to run) and Bimba-Multiplayer.zip (to send).
#   client\build.bat, then in server\: npm install && npm run build, then: python package.py
# Optional: dumbpipe.exe next to this file (needed for invites over the internet), and the FL Studio
# 2026 build in ..\client\out (goes to fl26\). This PC's node.exe is copied in, so anyone can host.
import hashlib, os, shutil, subprocess, sys, time, zipfile

here = os.path.dirname(os.path.abspath(__file__))
out = os.path.join(here, 'client', 'out')
experimental = '--experimental' in sys.argv          # only taken by people who switched that on
public = experimental or '--public' in sys.argv                      # what release.py uploads: no webhook, its own folder
dest = os.path.join(out, 'public') if public else out
live = os.path.join(dest, 'Bimba-Multiplayer')       # the folder to run
app = os.path.join(dest, 'stage')                    # built here, then swapped into it
shutil.rmtree(app, ignore_errors=True)
if public:
    shutil.rmtree(dest, ignore_errors=True)
os.makedirs(os.path.join(app, 'server'))


def put(src, *to):
    dst = os.path.join(app, *to)
    os.makedirs(os.path.dirname(dst), exist_ok=True)
    shutil.copy2(src, dst)


# BIMBA_LAUNCHER: ship this already released app instead of the built one (an unchanged file stays unflagged)
for f in ('bimba-multiplayer.exe', 'bimba_engine.dll'):
    put(f == 'bimba-multiplayer.exe' and os.environ.get('BIMBA_LAUNCHER') or os.path.join(out, f), f)
# reports from other people's PCs (crash logs, unsupported FL builds): to the relay in report-url.txt, else
# (private builds only) straight to the Discord webhook
targets = ['report-url.txt'] + ([] if public else ['report-webhook.txt'])
targets = [f for f in targets if os.path.exists(os.path.join(here, f))]
for f in targets + (['report.js'] if targets else []):
    put(os.path.join(here, f), f)
put(os.path.join(here, 'cloud.js'), 'cloud.js')       # the version button's downloads
for f in ('LICENSE', 'NOTICE', 'THIRD-PARTY.md'):
    put(os.path.join(here, '..', f), f)
dist = os.path.join(here, 'server', 'dist')
for f in os.listdir(dist):
    put(os.path.join(dist, f), 'server', f)
shutil.copytree(os.path.join(here, 'server', 'node_modules', 'ws'), os.path.join(app, 'server', 'node_modules', 'ws'))
if os.path.exists(os.path.join(here, 'dumbpipe.exe')):
    put(os.path.join(here, 'dumbpipe.exe'), 'dumbpipe.exe')
node = shutil.which('node')
if node:
    put(node, 'node.exe')
fl26 = os.path.join(here, '..', 'client', 'out')
if os.path.exists(os.path.join(fl26, 'bimba-multiplayer.exe')):
    for f in ('bimba-multiplayer.exe', 'bimba_engine.dll'):
        put(os.path.join(fl26, f), 'fl26', f)

with open(os.path.join(app, 'READ ME.txt'), 'w', newline='\r\n') as f:
    f.write('''Bimba-Multiplayer

Unzip everything into one folder and run bimba-multiplayer.exe.
It finds your FL Studio by itself: pick the version on the start screen.

NAME: you pick your username the first time you open the app. Change it any time in Settings.

HOST: click "Host a session". Your invite is copied: paste it to your friend.
      Nothing else to install. The session lasts until you close FL.
JOIN: the first time, copy the invite you were sent and click "Add <name> and join". The host
      gets a popup and lets you in (Settings can let friends in without asking). After that they are in your friends: just click "Join <name>" while they are hosting.
      Your invite stays the same every time. Settings > New invite stops the old one working.

AFTER A CRASH: "Recover after a crash" hosts again and opens a copy of the newest automatic save.

AFTER A SESSION: a "Session wrapped" card shows who cooked what; "Copy picture" puts it on your clipboard.

SESSION LOG: Documents\\bimba\\logs says who joined and what changed (file names, not folders). What a
joiner does is also written to the host's log. Knob turns are not logged.

UPDATES: the version button, bottom right: green is current, yellow or red means click it to update. Joining a host with a newer version updates your app and reopens it. A version that
comes out while you are joined is fetched within a minute and applies after you close FL.

FL Studio 2025 (every build from 25.1.0 to 25.2.5) and FL Studio 2024 (24.2.0 to 24.2.2).
New and not yet tried in a running FL: 25.1.0 to 25.1.5, 25.2.0 to 25.2.2, 24.2.0 and 24.2.1.
Mixing 2024 and 2025: the FL 2024 person has to host. Third-party VSTs must be
installed on both PCs.
Different 2025 builds can play together: let the OLDER one host. 25.1 hosting 25.2 is new and
not yet tried live. A 25.1 cannot join a 25.2 host.
FL Studio 2026 runs from the fl26 folder. It can also join a friend who hosts with FL 2025 or 2024
(experimental: effect slots 11 to 25 and new arrangements don't sync). FL 26.1.0 to 26.2.3 sync;
a newer one may not (the app says why and leaves FL alone).

BACKUPS: a copy of your project is saved every 2 minutes in Documents\\bimba\\backups (the last 60).

Unofficial and unsigned. It can crash FL: work on a copy of your project.
The two PCs connect directly, encrypted, or through n0's relays when they can't (dumbpipe.exe, MIT/Apache-2.0).
Hosting runs on node.exe (Node.js, MIT).
''')

# Auto-update: the files a joiner takes from the host, signed (client/launcher/update.h). node.exe and
# node_modules stay as installed.
names = ['bimba-multiplayer.exe', 'bimba_engine.dll']
names += [f for f in ('dumbpipe.exe', 'report.js', 'report-url.txt', 'report-webhook.txt', 'cloud.js') if os.path.exists(os.path.join(app, f))]
for sub in ('server', 'fl26'):
    d = os.path.join(app, sub)
    names += sorted(sub + '/' + f for f in os.listdir(d) if os.path.isfile(os.path.join(d, f))) if os.path.isdir(d) else []
manifest = os.path.join(app, 'update.manifest')
with open(manifest, 'wb') as f:
    f.write(b'bimba-update %d\nversion %d\n' % (2 if experimental else 1, int(time.time())))
    for n in names:
        with open(os.path.join(app, n), 'rb') as src:
            f.write(('%s %s\n' % (hashlib.sha256(src.read()).hexdigest(), n)).encode())
subprocess.check_call([os.path.join(out, 'sign.exe'), 'sign', os.path.join(here, 'update-signing.key'),
                       manifest, os.path.join(app, 'update.sig')])

zpath = os.path.join(dest, 'Bimba-Multiplayer.zip')
with zipfile.ZipFile(zpath, 'w', zipfile.ZIP_DEFLATED) as z:
    for root, _, files in os.walk(app):
        for f in files:
            p = os.path.join(root, f)
            z.write(p, os.path.relpath(p, app))
# one file to hand out: the installer with the zip appended (tar.exe reads a zip behind a program)
setup = os.path.join(dest, 'Bimba-Multiplayer-Setup.exe')
with open(setup, 'wb') as f:
    for part in (os.path.join(out, 'setup_stub.exe'), zpath):
        with open(part, 'rb') as src:
            shutil.copyfileobj(src, f)


def same(x, y):
    with open(x, 'rb') as f, open(y, 'rb') as g:
        return f.read() == g.read()


# Into the running folder, one file at a time: a running exe or loaded dll can't be overwritten, only
# renamed aside (the app deletes *.old at its next start). The manifest last, so nobody takes half a build.
files = [os.path.relpath(os.path.join(r, f), app) for r, _, fs in os.walk(app) for f in fs]
for rel in sorted(files, key=lambda n: (n == 'update.manifest', n == 'update.sig')):
    src, dst = os.path.join(app, rel), os.path.join(live, rel)
    os.makedirs(os.path.dirname(dst), exist_ok=True)
    if os.path.exists(dst) and same(src, dst):
        continue
    try:
        os.replace(src, dst)
    except PermissionError:
        os.replace(dst, dst + '.old')
        os.replace(src, dst)
shutil.rmtree(app, ignore_errors=True)
print(live)
print(setup, os.path.getsize(setup))
print(zpath, os.path.getsize(zpath))
