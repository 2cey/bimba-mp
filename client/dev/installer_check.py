# Checks whether a FL Studio version works, straight from Image-Line's installer (nothing is installed or run):
#   python installer_check.py <out folder> <flstudio_win64_X.exe> [more...]
# Takes FLEngine_x64.dll out of the installer into <out folder>/<version>/ (kept, so a rerun is instant) and, for
# FL 2026, looks up every signature of engine/fl_addrs.h in it. Each must occur exactly once, or the engine would
# run with sync off. Installers that Image-Line did not sign are refused. Standard library only.
# This proves the addresses are found, not that syncing works: only running that FL proves that.
import lzma, mmap, os, re, struct, subprocess, sys

HERE = os.path.dirname(os.path.abspath(__file__))
SIGS = os.path.join(HERE, '..', 'engine', 'fl_addrs.h')
ALT = os.path.join(HERE, '..', 'engine', 'fl_addrs_alt.h')
BASE = 0x400000


def signed_by_image_line(path):
    ps = ('$s = Get-AuthenticodeSignature -LiteralPath $env:CHECK_FILE; '
          '"$($s.Status)|$($s.SignerCertificate.Subject)|$($s.SignerCertificate.Issuer)"')
    out = subprocess.run(['powershell', '-NoProfile', '-Command', ps], capture_output=True, text=True,
                         env=dict(os.environ, CHECK_FILE=os.path.abspath(path))).stdout
    status, subject, issuer = (out.strip().split('|') + ['', '', ''])[:3]
    return status == 'Valid' and 'Image Line' in subject and 'DigiCert' in issuer


def big_files(path):
    """The programs over 3 MB packed in Image-Line's installer, a non-solid NSIS with LZMA. Two layouts: installers
    since FL 26.2 are 64-bit (8-byte lengths, each file in 2 MB chunks), older ones 32-bit (one stream a file)."""
    with open(path, 'rb') as f, mmap.mmap(f.fileno(), 0, access=mmap.ACCESS_READ) as m:
        at = m.find(b'\xef\xbe\xad\xdeNullsoftInst') - 4
        if at < 0:
            raise ValueError('not an NSIS installer')
        wide = bool(struct.unpack_from('<I', m, at)[0] & 0x40)
        pos, head = at + 36, 8 if wide else 4

        def stream(c):                                  # 5 property bytes, then raw LZMA of unknown size
            return lzma.LZMADecompressor(lzma.FORMAT_ALONE).decompress(c[:5] + b'\xff' * 8 + c[5:])

        def chunks(p, n):
            end = p + n
            while p + 3 < end:
                k = int.from_bytes(m[p:p + 3], 'little')
                yield stream(m[p + 3:p + 3 + k])
                p += 3 + k

        while pos + head < len(m):
            word = int.from_bytes(m[pos:pos + head], 'little')
            flag = 1 << (head * 8 - 1)
            packed, n, p = word & flag, word & (flag - 1), pos + head
            if n > len(m) - p:
                break
            if packed and n > 3_000_000:
                try:
                    if wide:
                        it = chunks(p, n)
                        first = next(it)
                        if first[:2] == b'MZ':
                            yield first + b''.join(it)
                    elif lzma.LZMADecompressor(lzma.FORMAT_ALONE).decompress(
                            m[p:p + 5] + b'\xff' * 8 + m[p + 5:p + 4096], 2) == b'MZ':
                        yield stream(m[p:p + n])
                except (lzma.LZMAError, StopIteration):
                    pass
            pos = p + n


def file_version(data):
    at = data.rfind(b'\xbd\x04\xef\xfe')            # VS_FIXEDFILEINFO
    ms, ls = struct.unpack_from('<II', data, at + 8)
    return '%d.%d.%d.%d' % (ms >> 16, ms & 0xffff, ls >> 16, ls & 0xffff)


def engine_from(installer, out):
    name = re.search(r'(\d+\.\d+\.\d+\.\d+)', os.path.basename(installer))
    done = name and os.path.join(out, name.group(1), 'FLEngine_x64.dll')
    if done and os.path.exists(done):
        return done
    if not signed_by_image_line(installer):
        raise ValueError('not signed by Image-Line: refused')
    mark = 'FL Studio engine'.encode('utf-16le')
    for data in big_files(installer):
        if mark in data:
            path = os.path.join(out, file_version(data), 'FLEngine_x64.dll')
            os.makedirs(os.path.dirname(path), exist_ok=True)
            with open(path, 'wb') as f:
                f.write(data)
            return path
    raise ValueError('no FL Studio engine in this installer')


def text_section(d):
    pe = struct.unpack_from('<I', d, 0x3c)[0]
    n, opt = struct.unpack_from('<H', d, pe + 6)[0], struct.unpack_from('<H', d, pe + 20)[0]
    for i in range(n):
        o = pe + 24 + opt + 40 * i
        if d[o:o + 8].rstrip(b'\0') == b'.text':
            vsize, rva, rsize, raw = struct.unpack_from('<IIII', d, o + 8)
            return d[raw:raw + min(vsize, rsize)], rva
    raise ValueError('no .text section')


def signatures(header):
    return re.findall(r'^FLA\((\w+),\s*(0x[0-9a-f]+|0),\s*(-?\d+),\s*(\d+), "([^"]+)"\)', header, re.M)


def alternates(header):
    return re.findall(r'^FLB\((\w+),\s*(-?\d+),\s*(\d+), "([^"]+)"\)', header, re.M)


def matches(text, pat):
    rx = b''.join(b'.' if b == '??' else re.escape(bytes([int(b, 16)])) for b in pat.split())
    return [m.start() for m in re.finditer(b'(?=' + rx + b')', text, re.S)]


def resolve(text, rva, sigs, alt=()):
    """name -> (address, '') or (None, why). A signature with no table address is optional (a later FL's)."""
    found = {}
    for name, va, off, nx, pat in sigs:
        hits = matches(text, pat)
        for alt_name, alt_off, alt_nx, alt_pat in alt:              # as the engine: only when the first fails
            if len(hits) != 1 and alt_name == name:
                other = matches(text, alt_pat)
                if len(other) == 1:
                    hits, off, nx = other, alt_off, alt_nx
        if len(hits) != 1:
            found[name] = (None, ('not found' if not hits else 'found %d times' % len(hits)) + ('' if int(va, 16) else ' (optional)'))
            continue
        at = hits[0]
        addr = rva + at
        if int(off) >= 0:
            addr += int(nx) + struct.unpack_from('<i', text, at + int(off))[0]
        found[name] = (BASE + addr, '')
    return found


def main(out, installers):
    sigs = signatures(open(SIGS, encoding='utf-8').read())
    alt = alternates(open(ALT, encoding='utf-8').read())
    bad = 0
    for installer in installers:
        label = os.path.basename(installer)
        try:
            engine = engine_from(installer, out)
            version = os.path.basename(os.path.dirname(engine))
            if not version.startswith('26.'):
                print('%s: engine %s saved (FL 2024/2025 need a table row: fl2025/client/dev/sigscan.py)' % (label, version))
                continue
            found = resolve(*text_section(open(engine, 'rb').read()), sigs, alt)
            missing = ['%s %s' % (n, why) for n, (a, why) in found.items() if a is None]
            required = [m for m in missing if 'optional' not in m]
            bad += bool(required)
            print('%s: FL %s, %d of %d signatures found%s%s' % (label, version, len(found) - len(missing), len(found),
                  '' if not missing else '; ' + ', '.join(missing), '  <-- SYNC WOULD BE OFF' if required else ''))
        except (OSError, ValueError) as e:
            bad += 1
            print('%s: %s' % (label, e))
    return 1 if bad else 0


if __name__ == '__main__':
    if len(sys.argv) < 3:
        sys.exit(__doc__ or 'usage: installer_check.py <out folder> <installer.exe>...')
    sys.exit(main(sys.argv[1], sys.argv[2:]))
