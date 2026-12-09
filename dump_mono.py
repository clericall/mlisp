import UnityPy

path = r"C:\Users\kolaimn\Desktop\MLESP\game_assets\Atlas_OneHeroIcon01.unity3d"
env = UnityPy.load(path)
for o in env.objects:
    if o.type.name == "MonoBehaviour":
        try:
            tt = o.read_typetree()
            print("TYPETREE OK")
            print(tt)
        except Exception as e:
            print("typetree FAIL:", repr(e))
            raw = o.get_raw_data()
            print("raw len", len(raw))
            print(raw[:200])
        break
