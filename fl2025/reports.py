"""Downloads the crash reports the app sent (report-relay/) into Documents\\bimba-logs\\reports. Only new ones.

    py -3.12 reports.py          key: one line in reports.key, next to this file
"""
import json, os, re, sys, urllib.parse, urllib.request

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(os.path.expanduser('~'), 'Documents', 'bimba-logs', 'reports')


def line(name):
    with open(os.path.join(HERE, name), encoding='utf-8-sig') as f:
        return f.read().strip()


def get(url, key):
    r = urllib.request.Request(url, headers={'authorization': 'Bearer ' + key, 'User-Agent': 'bimba-reports'})
    with urllib.request.urlopen(r, timeout=60) as answer:
        return answer.read()


def file_name(report):
    """What comes from the relay was sent by anyone: nothing in it may pick the folder."""
    return re.sub(r'[^\w.-]', '_', '%s_%s' % (report.get('id', ''), report.get('name', '')))[:150].lstrip('.')


def main():
    url, key = line('report-url.txt').rstrip('/'), line('reports.key')
    os.makedirs(OUT, exist_ok=True)
    new = 0
    for report in json.loads(get(url + '/', key)):
        path = os.path.join(OUT, file_name(report))
        if os.path.exists(path):
            continue
        data = get(url + '/' + urllib.parse.quote(report['id']), key)
        with open(path, 'wb') as f:
            f.write(data)
        new += 1
        print('%s  (%s, %d KB)' % (path, report.get('line', ''), len(data) // 1024))
    print('%d new report%s in %s' % (new, '' if new == 1 else 's', OUT))


if __name__ == '__main__':
    if sys.argv[1:] == ['--selftest']:
        assert file_name({'id': '../..', 'name': '..\\..\\x'}) == '_.._.._.._x'
        print('OK')
    else:
        main()
