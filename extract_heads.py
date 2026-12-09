import os
import UnityPy

OUT = r"C:\Users\kolaimn\Desktop\MLESP\icons_out"
os.makedirs(OUT, exist_ok=True)

env = UnityPy.load(r"C:\Users\kolaimn\Desktop\MLESP\game_assets\Atlas_Hero_Head.unity3d")
n = 0
for o in env.objects:
    if o.type.name != "Texture2D":
        continue
    d = o.read()
    name = d.m_Name or ""
    if not name.startswith("HeroHead"):
        continue
    img = d.image.convert("RGBA")
    img.save(os.path.join(OUT, name + ".png"))
    lo, hi = img.getextrema()[3]
    print(name, img.size, "alpha", lo, hi)
    n += 1
print("written", n)
