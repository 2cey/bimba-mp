# Checks the engine's FlBuild rows against real engine files (nothing is run):
#   python verify_rows.py <folder with <version>/FLEngine_x64.dll> [...versions]
# A function address must be a function start (.pdata; leaf functions have none and are checked for a call to them),
# a global must be referenced by code. A row that was mapped wrongly fails many of these at once.
# Needs pefile, capstone, numpy. Engines come from Image-Line's installers: ../../../client/dev/installer_check.py.
import os, re, sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, '..', '..', '..', 'client', 'dev'))
from flsigs_joint import Build

NOT_CODE_NAMES = {'MARKTYPE'}          # a class reference inside .text, not a function


def rows(src):
    table = src[src.index('static const FlBuild k_flBuilds[]'):]
    table = table[:table.index('\n};')]
    for chunk in table.split('.build = L"')[1:]:
        version = chunk[:chunk.index('"')]
        fields = {k: int(v, 16) for k, v in re.findall(r'\.([A-Z][A-Z0-9_]*)\s*=\s*(0x[0-9a-fA-F]+)', chunk)}
        yield version, fields


def check(build, fields, addresses):
    starts = set(build.st.tolist())
    bad = []
    for name in addresses:
        va = fields.get(name)
        if not va:                      # 0: this FL has none (FL 2024: no MIXCNT; msgbox 2: no MSGBOX_CORE)
            continue
        in_text = build.t0 <= va < build.t0 + len(build.T)
        if in_text and name not in NOT_CODE_NAMES:
            if va not in starts and (build.func(va) is not None or not build.refs(va)):
                bad.append('%s 0x%x: not a function start' % (name, va))
        elif not build.refs(va):
            bad.append('%s 0x%x: nothing refers to it' % (name, va))
    return bad


def main(folder, wanted):
    src = open(os.path.join(HERE, '..', 'engine', 'flim_engine.c'), encoding='utf-8').read()
    addresses = re.search(r'uint64_t (REC, MUTE[^;]+);', src).group(1).split(', ')
    failed = 0
    for version, fields in rows(src):
        path = os.path.join(folder, version, 'FLEngine_x64.dll')
        if (wanted and version not in wanted) or not os.path.exists(path):
            continue
        build = Build(path)
        n = sum(bool(fields.get(a)) for a in addresses)
        bad = check(build, fields, addresses)
        failed += bool(bad)
        print('%s: %d of %d addresses check out' % (version, n - len(bad), n))
        for line in bad:
            print('   ' + line)
    return 1 if failed else 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1], sys.argv[2:]))
