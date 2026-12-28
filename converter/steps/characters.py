"""characters.py <output> <file>...: every character used in the texts of the game."""
import sys,UnityPy
S=set()
def add(v):
    if isinstance(v,str): S.update(v)
    elif isinstance(v,(bytes,bytearray,memoryview)): S.update(bytes(v).decode("utf-8","ignore"))
for f in sys.argv[2:]:
    for o in UnityPy.load(f).objects:
        if o.type.name=="TextAsset":
            t=o.read_typetree(); add(t.get("m_Script"))
        elif o.type.name=="MonoBehaviour":
            S.update(o.get_raw_data().decode("utf-8","ignore")) if False else None
            b=bytes(o.get_raw_data())
            if any(x>0xe2 for x in b[::1]):
                import re
                for m in re.finditer(rb"(?:[\xc3-\xdf][\x80-\xbf]|[\xe0-\xef][\x80-\xbf]{2}|[\x20-\x7e]){4,}",b): S.update(m[0].decode("utf-8","ignore"))
open(sys.argv[1],"w",encoding="utf-8").write("".join(sorted(S)))
c=sorted(S); print(len(c),"caracteres ; CJK",sum(0x2e80<=ord(x)<0xa000 for x in c),"hangul",sum(0xac00<=ord(x)<0xd7a4 for x in c),"cyrillique",sum(0x400<=ord(x)<0x530 for x in c))
