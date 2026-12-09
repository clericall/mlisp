import UnityPy

env = UnityPy.load(r"C:\Users\kolaimn\Desktop\MLESP\game_assets\Atlas_Hero_Head.unity3d")
for o in env.objects:
    print("OBJ", o.type.name)
    if o.type.name == "MonoBehaviour":
        try:
            tt = o.read_typetree()
            if isinstance(tt, dict):
                print("   keys:", list(tt.keys()))
                print("   mSprites:", len(tt.get("mSprites") or []))
        except Exception as e:
            print("   typetree err:", repr(e))
    elif o.type.name == "Texture2D":
        d = o.read()
        print("   tex", repr(d.m_Name), d.m_Width, d.m_Height)
