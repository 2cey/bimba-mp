"""build.bat keeps a program it already built while its sources are the same: a rebuild is a new file to
antivirus even when the code is not, and can be flagged again.

    py -3.12 keep.py PROGRAM SOURCE...          exit 0: keep PROGRAM. exit 1: compile it, then --save.
    py -3.12 keep.py --save PROGRAM SOURCE...   a SOURCE is a file or a folder
    py -3.12 keep.py --selftest
"""
import hashlib, os, sys


def digest(sources):
    h = hashlib.sha256()
    for source in sources:
        if os.path.isdir(source):
            files = sorted(os.path.join(base, f) for base, _, names in os.walk(source) for f in names)
        else:
            files = [source]                            # a missing file is an error, never an empty one
        for path in files:
            with open(path, 'rb') as f:
                data = f.read()
            name = os.path.relpath(path, source)        # not the folder's own place: a moved clone still matches
            h.update(('%s %d\n' % (name, len(data))).encode() + data)
    return h.hexdigest()


def stamp(program, sources):
    return '%s %s\n' % (digest(sources), digest([program]))


def keep(program, sources):
    try:
        with open(program + '.from', encoding='ascii') as f:
            return f.read() == stamp(program, sources)
    except FileNotFoundError:
        return False


def save(program, sources):
    with open(program + '.from', 'w', encoding='ascii') as f:
        f.write(stamp(program, sources))


def selftest():
    import tempfile
    with tempfile.TemporaryDirectory() as d:
        src = os.path.join(d, 'src')
        os.mkdir(src)
        program, code = os.path.join(d, 'a.exe'), os.path.join(src, 'a.c')

        def write(path, text):
            with open(path, 'w') as f:
                f.write(text)

        write(code, '1')
        write(program, 'x')
        assert not keep(program, [src])                 # never saved
        save(program, [src])
        assert keep(program, [src])
        write(code, '2')
        assert not keep(program, [src])                 # source changed
        write(code, '1')
        write(os.path.join(src, 'b.h'), '')
        assert not keep(program, [src])                 # source added
        os.remove(os.path.join(src, 'b.h'))
        write(program, 'y')
        assert not keep(program, [src])                 # somebody else's program
        os.remove(program)
        try:
            assert not keep(program, [src])
        except FileNotFoundError:
            pass                                        # exits non-zero, so build.bat compiles
    print('OK')


if __name__ == '__main__':
    args = sys.argv[1:]
    if args == ['--selftest']:
        selftest()
    elif len(args) > 2 and args[0] == '--save':
        save(args[1], args[2:])
    elif len(args) > 1:
        if not keep(args[0], args[1:]):
            sys.exit(1)
        print('unchanged, kept: ' + os.path.basename(args[0]))
    else:
        sys.exit(__doc__)
