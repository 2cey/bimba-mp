"""art/bimba-fruit.svg, bimba-splash.svg -> bimba.png, both apps' .ico and FL splash (Edge draws the SVG; needs Pillow).
    py -3.12 art/make_icon.py"""
import os, subprocess, tempfile
from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
EDGE = next(p for p in (os.path.expandvars(r'%ProgramFiles(x86)%\Microsoft\Edge\Application\msedge.exe'),
                        os.path.expandvars(r'%ProgramFiles%\Microsoft\Edge\Application\msedge.exe')) if os.path.exists(p))


def render(name, w, h):
    with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as tmp:
        shot = os.path.join(tmp, 'shot.png')
        subprocess.run([EDGE, '--headless', '--disable-gpu', '--hide-scrollbars', '--force-device-scale-factor=1',
                        '--user-data-dir=' + os.path.join(tmp, 'p'), '--default-background-color=00000000',
                        '--window-size=%d,%d' % (w, h), '--screenshot=' + shot,
                        'file:///' + os.path.join(HERE, name).replace('\\', '/')],
                       check=True, timeout=60, capture_output=True)
        img = Image.open(shot).convert('RGBA')
        img.load()
    assert img.size == (w, h) and img.getpixel((w // 2, h // 2))[3] == 255, 'bad render of ' + name
    return img


art = render('bimba-fruit.svg', 1024, 1024)
assert art.getpixel((0, 0))[3] == 0, 'the icon lost its transparency'
art = art.crop(art.getbbox())                      # fill the icon: no wasted border
side = max(art.size)
square = Image.new('RGBA', (side, side), (0, 0, 0, 0))
square.paste(art, ((side - art.width) // 2, (side - art.height) // 2))
square.resize((512, 512), Image.LANCZOS).save(os.path.join(HERE, 'bimba.png'))
for ico in ('client/launcher/pulp.ico', 'fl2025/client/launcher/flim.ico'):
    square.resize((256, 256), Image.LANCZOS).save(os.path.join(ROOT, ico), format='ICO',
                                                  sizes=[(s, s) for s in (16, 24, 32, 48, 64, 128, 256)])

splash = render('bimba-splash.svg', 804, 520)      # 804 px at 192 DPI: FL draws it 1:1 at 150% scaling
for png in ('client/engine/splash.png', 'fl2025/client/engine/splash.png'):
    splash.save(os.path.join(ROOT, png), dpi=(192, 192), optimize=True)
print('wrote the icons and splashes')
