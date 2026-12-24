# The frames bimba3d.py rendered -> one 8-column sprite sheet for the app, with a glow on the eyes.
#   py sheet.py <frame dir> [out.png] [columns]
import os, sys, glob
from PIL import Image, ImageChops, ImageFilter

def glow(im):
    """A halo round what is pure white up in the head: the eyes."""
    r, g, b, a = im.split()
    white = ImageChops.darker(ImageChops.darker(r, g), b).point(lambda v: 255 if v > 228 else 0)
    head = Image.new("L", im.size, 0)
    w, h = im.size
    head.paste(255, (int(w * 0.39), int(h * 0.21), int(w * 0.61), int(h * 0.34)))
    halo = ImageChops.multiply(white, head).filter(ImageFilter.GaussianBlur(w / 110)).point(lambda v: min(255, v * 4))
    light = Image.new("RGBA", im.size, (214, 190, 255, 0))
    light.putalpha(halo)
    return Image.alpha_composite(im, light)

frames = sorted(glob.glob(os.path.join(sys.argv[1], "f*.png")))
out = sys.argv[2] if len(sys.argv) > 2 else os.path.join(os.path.dirname(__file__), "..", "..", "fl2025", "client", "launcher", "mascot.png")
cols = int(sys.argv[3]) if len(sys.argv) > 3 else 8
size = Image.open(frames[0]).size[0]
sheet = Image.new("RGBA", (cols * size, (len(frames) + cols - 1) // cols * size))
for i, f in enumerate(frames):
    sheet.paste(glow(Image.open(f).convert("RGBA")), (i % cols * size, i // cols * size))
sheet.save(out, optimize=True)
assert len(frames) == 48 or len(sys.argv) > 2, "the app expects 48 frames"
print(out, sheet.size, len(frames), "frames", os.path.getsize(out), "bytes")
