"""Uploads files to VirusTotal through its API (no CAPTCHA) and exits 1 unless Microsoft passes every one.

    py -3.12 vt_scan.py file...        key: one line in fl2025/vt-api.key (free account on virustotal.com)
    py -3.12 vt_scan.py --selftest
"""
import hashlib, json, os, sys, time, urllib.error, urllib.request, uuid

KEY = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'fl2025', 'vt-api.key')
API = 'https://www.virustotal.com/api/v3'

def verdict(results):
    """Why a file with these engine results may not be released ([] = it may). Only Microsoft counts (the
    owner's call): smaller engines flag any unsigned build of this kind."""
    microsoft = results.get('Microsoft', {})
    category = microsoft.get('category')
    if category in ('undetected', 'harmless'):
        return []
    if category in ('malicious', 'suspicious'):
        return ['Microsoft: %s' % microsoft.get('result')]
    return ['Microsoft: no verdict (%s)' % category]        # a timeout is not a pass


def call(key, url, body=None, content_type=None):
    time.sleep(16)            # the free key allows 4 requests a minute
    headers = {'x-apikey': key, 'User-Agent': 'release-scan'}
    if content_type:
        headers['Content-Type'] = content_type
    with urllib.request.urlopen(urllib.request.Request(url, body, headers), timeout=600) as r:
        return json.load(r)['data']


def scan(key, path, data):
    mark = uuid.uuid4().hex
    body = (('--%s\r\nContent-Disposition: form-data; name="file"; filename="%s"\r\n\r\n'
             % (mark, os.path.basename(path))).encode() + data + ('\r\n--%s--\r\n' % mark).encode())
    url = call(key, API + '/files/upload_url') if len(data) > 32_000_000 else API + '/files'
    try:
        analysis = call(key, url, body, 'multipart/form-data; boundary=' + mark)['id']
    except urllib.error.HTTPError as e:
        if e.code != 409:                        # 409: it already has this file in hand, so ask for a new scan
            raise
        analysis = call(key, '%s/files/%s/analyse' % (API, hashlib.sha256(data).hexdigest()), b'')['id']
    for _ in range(60):
        a = call(key, API + '/analyses/' + analysis)['attributes']
        if a['status'] == 'completed':
            return a['results']
    sys.exit('STOPPED: VirusTotal did not finish %s' % path)


def check(paths):
    if not os.path.exists(KEY):
        sys.exit('STOPPED: no VirusTotal API key in %s, so nothing can be scanned or published.' % KEY)
    with open(KEY, encoding='utf-8-sig') as f:
        key = f.read().strip()
    failed = []
    for path in paths:
        with open(path, 'rb') as f:
            data = f.read()
        bad = verdict(scan(key, path, data))
        print('%s %s  https://www.virustotal.com/gui/file/%s'
              % ('FAIL' if bad else 'pass', os.path.basename(path), hashlib.sha256(data).hexdigest()), flush=True)
        for line in bad:
            print('     ' + line)
        failed += [path] if bad else []
    if failed:
        sys.exit('STOPPED: %d of %d files are flagged.' % (len(failed), len(paths)))


def selftest():
    clean = {'Microsoft': {'category': 'undetected'}}
    flag = {'category': 'malicious', 'result': 'x'}
    assert verdict(clean) == []
    assert verdict(dict(clean, Trapmine=flag, Tamiza=flag)) == []
    assert verdict({'Microsoft': flag}) == ['Microsoft: x']
    assert verdict({'Microsoft': {'category': 'timeout'}})
    assert verdict({})
    global call
    real, asked = call, []
    def fake(key, url, body=None, content_type=None):
        asked.append(url)
        if url == API + '/files':
            raise urllib.error.HTTPError(url, 409, 'Conflict', None, None)
        return {'id': 'a'} if url.endswith('/analyse') else {'attributes': {'status': 'completed', 'results': clean}}
    call = fake
    assert scan('k', 'x.exe', b'x') == clean and asked[1].endswith('/analyse')
    call = real
    print('OK')


if __name__ == '__main__':
    if sys.argv[1:] == ['--selftest']:
        selftest()
    elif sys.argv[1:]:
        check(sys.argv[1:])
    else:
        sys.exit(__doc__)
