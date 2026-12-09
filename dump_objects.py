import os
from collections import Counter
import UnityPy

SRC = r"C:\Users\kolaimn\Desktop\MLESP\game_assets"

for fn in sorted(os.listdir(SRC)):
    if not fn.endswith(".unity3d"):
        continue
    env = UnityPy.load(os.path.join(SRC, fn))
    c = Counter(o.type.name for o in env.objects)
    print("==", fn, "->", dict(c))
    for o in env.objects:
        try:
            d = o.read()
            print("     ", o.type.name, getattr(d, "m_Name", ""))
        except Exception as e:
            print("     ", o.type.name, "ERR", repr(e))
