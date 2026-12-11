"""Contact sheet of the test frames: python tools/contact.py [game/shots] [out.png] [step]"""
import glob, sys
from PIL import Image
d = sys.argv[1] if len(sys.argv) > 1 else 'game/shots'
out = sys.argv[2] if len(sys.argv) > 2 else 'scratch/contact.png'
step = int(sys.argv[3]) if len(sys.argv) > 3 else 1
fs = sorted(glob.glob(d + '/frame_*.bmp'))[::step][:12]
ims = [Image.open(f).convert('RGB') for f in fs]
w, h = ims[0].size
s = 0.4
tw, th = int(w * s), int(h * s)
sheet = Image.new('RGB', (tw * 3, th * ((len(ims) + 2) // 3)), 'white')
for i, im in enumerate(ims):
    sheet.paste(im.resize((tw, th)), ((i % 3) * tw, (i // 3) * th))
sheet.save(out)
print(out, len(ims))
