"""Auto-update end to end, without FL: session server hands out a signed app folder, t_update installs it.
Needs client\\build.bat, server build and harness\\build.bat first:  py -3.12 update_test.py"""
import hashlib, os, shutil, subprocess, sys, tempfile, time, urllib.request

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, '..', '..', '..'))
OUT = os.path.join(ROOT, 'client', 'out')
TOOL = os.path.join(HERE, 't_update.exe')
FILES = ['bimba-multiplayer.exe', 'bimba_engine.dll', 'server/server.js', 'fl26/bimba_engine.dll']
failed = []


def write(folder, name, data):
    path = os.path.join(folder, name)
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, 'wb') as f:
        f.write(data)


def read(folder, name):
    try:
        with open(os.path.join(folder, name), 'rb') as f:
            return f.read()
    except FileNotFoundError:
        return None


def publish(folder, version, files, channel=1):
    for name, data in files.items():
        write(folder, name, data)
    text = 'bimba-update %d\nversion %d\n' % (channel, version)
    text += ''.join('%s %s\n' % (hashlib.sha256(d).hexdigest(), n) for n, d in files.items())
    write(folder, 'update.manifest', text.encode())
    subprocess.check_call([os.path.join(OUT, 'sign.exe'), 'sign', os.path.join(ROOT, 'update-signing.key'),
                           os.path.join(folder, 'update.manifest'), os.path.join(folder, 'update.sig')])


def check(name, ok):
    print('PASS' if ok else 'FAIL', name)
    if not ok:
        failed.append(name)


def main():
    tmp = tempfile.mkdtemp(prefix='bimba_update_')
    host, friend = os.path.join(tmp, 'host'), os.path.join(tmp, 'friend')
    tool = open(TOOL, 'rb').read()
    old = {n: b'old ' + n.encode() for n in FILES}
    new = {n: b'new ' + n.encode() for n in FILES}
    # the friend's "app" is the test tool itself, so the update has to replace the exe that is running
    old['bimba-multiplayer.exe'] = tool
    new['bimba-multiplayer.exe'] = tool + b'newer build'
    port = 18431
    env = dict(os.environ, PORT=str(port), FLIM_BIND='127.0.0.1', FLIM_UPDATE_DIR=host)
    publish(host, 200, new)
    server = subprocess.Popen(['node', os.path.join(ROOT, 'server', 'dist', 'server.js')], env=env,
                              stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)

    def run(version=100, *extra, channel=1):
        shutil.rmtree(friend, ignore_errors=True)
        publish(friend, version, old, channel)
        exe = os.path.join(friend, 'bimba-multiplayer.exe')
        return subprocess.check_output([exe, str(port), friend + os.sep] + list(extra), text=True).split()[0]

    def unchanged():
        leftovers = [f for _, _, fs in os.walk(friend) for f in fs if f.endswith('.new')]
        return all(read(friend, n) == d for n, d in old.items()) and not leftovers

    def watch():
        """the friend is already in a session and up to date; a newer build appears on the host"""
        publish(host, 100, old)
        shutil.rmtree(friend, ignore_errors=True)
        publish(friend, 100, old)
        p = subprocess.Popen([os.path.join(friend, 'bimba-multiplayer.exe'), str(port), friend + os.sep, 'watch'],
                             stdout=subprocess.PIPE, text=True)
        time.sleep(1.2)
        publish(host, 200, new)
        text = p.communicate(timeout=30)[0].split()
        return text[0] if text else 'exit %s' % p.returncode

    try:
        for _ in range(50):
            try:
                urllib.request.urlopen('http://127.0.0.1:%d/health' % port, timeout=1)
                break
            except OSError:
                time.sleep(0.2)
        check('newer signed build is installed, running exe included',
              run() == '1' and all(read(friend, n) == d for n, d in new.items()))
        check('the new manifest is kept', read(friend, 'update.manifest') == read(host, 'update.manifest'))
        check('nothing to do when versions match', run(200) == '0' and unchanged())
        check('never goes back to an older build', run(300) == '0' and unchanged())

        publish(host, 200, new, channel=2)
        check('an experimental build is ignored without the setting', run() == '0' and unchanged())
        check('and installed with it', run(100, 'exp') == '1' and all(read(friend, n) == d for n, d in new.items()))
        publish(host, 200, new)
        check('an experimental copy moves on to a newer normal build', run(100, channel=2) == '1')

        write(host, 'bimba_engine.dll', b'swapped after signing')
        check('a file that does not match the manifest: refused, nothing changed', run() == '-1' and unchanged())
        write(host, 'bimba_engine.dll', new['bimba_engine.dll'])

        manifest = read(host, 'update.manifest')
        write(host, 'update.manifest', manifest.replace(b'version 200', b'version 999'))
        check('an edited manifest: refused, nothing changed', run() == '-1' and unchanged())
        write(host, 'update.manifest', manifest)

        check('a build published during a session is installed within the check interval',
              watch() == '1' and all(read(friend, n) == d for n, d in new.items()))

        write(host, 'secret.txt', b'not in the manifest')
        def status(path):
            try:
                return urllib.request.urlopen('http://127.0.0.1:%d/update/%s' % (port, path), timeout=5).status
            except urllib.error.HTTPError as e:
                return e.code
        check('server hands out listed files only',
              status('bimba_engine.dll') == 200 and status('secret.txt') == 404 and status('..%2fsecret.txt') == 404)
    finally:
        server.kill()
        time.sleep(0.3)
        shutil.rmtree(tmp, ignore_errors=True)
    print('%d failed' % len(failed))
    sys.exit(bool(failed))


main()
