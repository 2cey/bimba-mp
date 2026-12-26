"""Which installed plugins keep their state well enough to sync, without FL and without windows.

    py -3.12 -I vst_scan.py BUILD_DIR [--vst3] [--effects] [name ...]

BUILD_DIR holds probe64.exe and probe32.exe built from vst_probe.cpp. Plugins come from FL's own plugin
database (.nfo files). Instruments as VST2 by default; names (substring) narrow it down.
"""
import glob, json, os, re, subprocess, sys

DB = os.path.expanduser(r'~\Documents\Image-Line\FL Studio\Presets\Plugin database\Installed')


def nfo(path):
    raw = open(path, 'rb').read()
    text = raw.decode('utf-16' if raw[:2] in (b'\xff\xfe', b'\xfe\xff') else 'utf-8', 'replace').replace('\0', '')
    return dict(l.split('=', 1) for l in text.splitlines() if '=' in l)


def plugins(kind, fmt):
    for f in sorted(glob.glob(os.path.join(DB, kind, fmt, '*.nfo'))):
        d = nfo(f)
        file = d.get('ps_file_filename_0', '')
        if file:
            yield d.get('ps_name', os.path.basename(f)[:-4]), file, 32 if d.get('ps_file_bitsize_0') == '32' else 64


def verdict(out):
    """One word on syncing, and why, from the probe's output."""
    lines = out.splitlines()
    got = {l.split(' ', 1)[0]: l.split(' ', 1)[1] for l in lines if ' ' in l}
    stage = got.get('stage', 'start')
    if 'hung 1' in got.get('exit', ''):
        return 'BLOCKED' if 'window' in got else 'HUNG', 'stuck at "%s" %s' % (stage, got.get('window', ''))
    if 'error' in got:
        return 'NOT TESTED', got['error']
    if 'result' not in got:
        return 'CRASHED', 'during "%s" (%s)' % (stage, got.get('exit', '?'))
    r = dict(kv.split('=') for kv in got['result'].split())
    if r['chunks'] == '1' and int(r['bytes']) < 16:
        return 'UNCLEAR', 'saved almost nothing: it probably did not fully start without FL'
    # Bypass is the host's own switch and an unassigned macro drives nothing: plugins don't save either
    names = [l[5:] for l in lines if l.startswith('lost ') and not re.match(r'lost #\d+ (Bypass$|Unassigned)', l)]
    idle_lost = sum(1 for l in lines if l.startswith('lost ')) - len(names)
    why = []
    lost = 0
    if 'knobs' in r:
        carried, moved = map(int, r['knobs'].split('/'))
        differ, total = map(int, r['params_differ'].split('/'))
        lost, differ = moved - carried - idle_lost, differ - idle_lost
        if lost:
            why.append('%d of %d turned knobs did not arrive (%s)' % (lost, moved, ', '.join(names[:3])))
        if differ > lost:
            why.append('%d of %d settings differ on the other side' % (differ, total))
    if r.get('loaded') == '0':
        why.append('refused its own saved state')
    if r['idle_stable'] == '0':
        why.append('state changes by itself (the app has to guess that is not your edit)')
    if r['reload_stable'] == '0':
        why.append('saved bytes change on every reload (same guessing)')
    elif r['same_state'] == '0':
        why.append('saved bytes differ after a load, then stay put')
    if int(r['bytes']) > 1_000_000:
        why.append('big state: %.1f MB per change' % (int(r['bytes']) / 1e6))
    if int(r['load_ms']) > 250:
        why.append('%s ms freeze per incoming change' % r['load_ms'])
    # POOR is for settings not arriving; noisy bytes alone are mostly absorbed by the engine ("drift absorbed")
    bad = lost or r.get('loaded') == '0'
    return ('POOR' if bad else 'OK' if not why else 'OK, BUT'), '; '.join(why) or '%s bytes, loads in %s ms' % (r['bytes'], r['load_ms'])


def main():
    args = [a for a in sys.argv[1:] if not a.startswith('--')]
    build, names = args[0], [n.lower() for n in args[1:]]
    fmt = 'VST3' if '--vst3' in sys.argv else 'VST'
    kind = 'Effects' if '--effects' in sys.argv else 'Generators'
    for name, file, bits in plugins(kind, fmt):
        if names and not any(n in name.lower() for n in names):
            continue
        if not os.path.isfile(file):
            res, why, out = 'MISSING', 'file not there: ' + file, ''
        else:
            p = subprocess.run([os.path.join(build, 'probe%d.exe' % bits), '3' if fmt == 'VST3' else '2', file] + ([name] if fmt == 'VST3' else []),
                               capture_output=True, timeout=120)
            out = p.stdout.decode('utf-8', 'replace')
            res, why = verdict(out)
        print(json.dumps({'name': name, 'bits': bits, 'format': fmt, 'kind': kind, 'result': res, 'why': why}), flush=True)


def selftest():
    ok = 'stage load\nresult chunks=1 bytes=900 idle_stable=1 knobs=8/8 params_differ=0/90 same_state=1 reload_stable=1 load_ms=4\nexit 0 hung 0'
    assert verdict(ok)[0] == 'OK'
    assert verdict(ok.replace('knobs=8/8 params_differ=0/90', 'knobs=6/8 params_differ=2/90'))[0] == 'POOR'
    assert verdict(ok.replace('reload_stable=1', 'reload_stable=0'))[0] == 'OK, BUT'
    assert verdict(ok.replace('load_ms=4', 'load_ms=900'))[0] == 'OK, BUT'
    assert verdict('stage open\nexit 3221225477 hung 0')[0] == 'CRASHED'
    assert verdict(ok.replace('bytes=900', 'bytes=1'))[0] == 'UNCLEAR'
    assert verdict('lost #0 Bypass\n' + ok.replace('knobs=8/8 params_differ=0/90', 'knobs=7/8 params_differ=1/90'))[0] == 'OK'
    assert verdict('stage open\nwindow [Activate|#32770]\nexit 99 hung 1')[0] == 'BLOCKED'
    print('OK')


if __name__ == '__main__':
    selftest() if sys.argv[1:] == ['--selftest'] else main()
