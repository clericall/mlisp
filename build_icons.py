import os
import shutil

SRC = r"C:\Users\kolaimn\Desktop\MLESP\icons_out"
DST = r"C:\Users\kolaimn\Desktop\MLESP\icons"
os.makedirs(DST, exist_ok=True)

n = 0
skipped = []
for fn in sorted(os.listdir(SRC)):
    if not fn.startswith("HeroHead") or not fn.endswith(".png"):
        continue
    mid = fn[len("HeroHead"):-4]
    if not mid.isdigit():
        skipped.append(fn)
        continue
    shutil.copyfile(os.path.join(SRC, fn), os.path.join(DST, str(int(mid)) + ".png"))
    n += 1

print("copied", n, "->", DST)
print("skipped", skipped)
