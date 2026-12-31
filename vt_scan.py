"""Uploads files to VirusTotal through its API (no CAPTCHA) and exits 1 unless Microsoft passes every one.

    py -3.12 vt_scan.py file...        key: one line in fl2025/vt-api.key (free account on virustotal.com)
    py -3.12 vt_scan.py --selftest
"""
import hashlib, json, os, sys, time, urllib.error, urllib.request, uuid

KEY = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'fl2025', 'vt-api.key')
API = 'https://www.virustotal.com/api/v3'
# SHA-256 -> submission id of files a Microsoft analyst cleared ("the detection has been removed"). VirusTotal
# goes on showing its older verdict for them, so for exactly these bytes Microsoft's answer counts instead.
CLEARED = {
    'df9e2c14bc19f08d8841b5e7358921832548771a189aa909ced0f6772a914812': '4d77ab0b-8819-4cc1-bd91-fbc01cd22726',
    '0a555abb885cc99cb132acb23030993127bfa11b29338ba777bfb7d95ba337c4': '866f8b1c-3f4a-4623-a4eb-3533e6c880aa',
    'cd0e5d2045b9b853fa2458e119fdd02f64855174fca51497b44057c7d11c1703': 'dcb46de5-48a7-4466-97c3-0c1f7d000cc4',
    'e17f20ec3196c22cbf1937d74b3a37d274b87acd09d8e875af92d346771418e4': '357486ef-2b47-4f1e-9789-04d41e599bf3',
    '039a7a09e913de3c7d117359d37121e1e6fe4f556041b81ea28c71f06f80edaf': '4b031244-e6b5-4462-8ef2-a570cb475368',
    '3013b4355acd7d02367030445b3ac86625737c93b17b986d1bb6301d7320b002': 'adeb9e53-bea7-45e7-b46e-d401afe53b13',
    '4bd4ec054722f5882d180dc1553435003e8c3c721a76ab023d319cd781720387': '29be7c1e-8797-4d29-953a-f82dab7689f9',
}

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


def check(paths, report=False):
    """Stops the program if a file is flagged. report: hand the flagged ones back instead (experimental builds)."""
    if not os.path.exists(KEY):
        sys.exit('STOPPED: no VirusTotal API key in %s, so nothing can be scanned or published.' % KEY)
    with open(KEY, encoding='utf-8-sig') as f:
        key = f.read().strip()
    failed = []
    for path in paths:
        with open(path, 'rb') as f:
            data = f.read()
        sha = hashlib.sha256(data).hexdigest()
        bad = [] if sha in CLEARED else verdict(scan(key, path, data))
        print('%s %s  https://www.virustotal.com/gui/file/%s%s'
              % ('FAIL' if bad else 'pass', os.path.basename(path), sha,
                 '  (cleared by Microsoft, submission %s)' % CLEARED[sha] if sha in CLEARED else ''), flush=True)
        for line in bad:
            print('     ' + line)
        failed += [path] if bad else []
    if failed and not report:
        sys.exit('STOPPED: %d of %d files are flagged.' % (len(failed), len(paths)))
    return failed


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
    assert all(len(h) == 64 and h == h.lower() for h in CLEARED)
    call = real
    print('OK')


if __name__ == '__main__':
    if sys.argv[1:] == ['--selftest']:
        selftest()
    elif sys.argv[1:]:
        check(sys.argv[1:])
    else:
        sys.exit(__doc__)
