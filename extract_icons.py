import os
import UnityPy

SRC = r"C:\Users\kolaimn\Desktop\MLESP\game_assets"
OUT = r"C:\Users\kolaimn\Desktop\MLESP\icons_out"
os.makedirs(OUT, exist_ok=True)

total = 0
for fn in sorted(os.listdir(SRC)):
    if not fn.endswith(".unity3d"):
        continue
    env = UnityPy.load(os.path.join(SRC, fn))
    sprites = None
    main = None
    mask = None
    for o in env.objects:
        if o.type.name == "MonoBehaviour":
            try:
                tt = o.read_typetree()
            except Exception:
                continue
            if isinstance(tt, dict) and tt.get("mSprites"):
                sprites = tt["mSprites"]
        elif o.type.name == "Texture2D":
            d = o.read()
            n = (d.m_Name or "").lower()
            if n.endswith("_main"):
                main = d
            elif n.endswith("_mask"):
                mask = d
    if not sprites or main is None:
        print("skip", fn)
        continue
    mimg = main.image
    kimg = mask.image if mask is not None else None
    H = mimg.height
    print("==", fn, "sprites", len(sprites), "size", mimg.size)
    for s in sprites:
        name = s["name"]
        x, y, w, h = s["x"], s["y"], s["width"], s["height"]
        box = (x, H - (y + h), x + w, H - y)
        crop = mimg.crop(box).convert("RGBA")
        if kimg is not None:
            crop.putalpha(kimg.crop(box).convert("L"))
        crop.save(os.path.join(OUT, name + ".png"))
        total += 1
print("TOTAL sprites written:", total)
