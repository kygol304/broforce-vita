"""strip_types.py <input> <output>: writes a bundle again without the description of its types (the player already knows them). Compares every object."""
import sys, UnityPy
src, dst = sys.argv[1:]
def objets(p):
    e = UnityPy.load(p); r = {}
    for f in e.files.values():
        for n, sf in getattr(f, "files", {}).items():
            if hasattr(sf, "objects"):
                for i, o in sf.objects.items(): r[n, i] = (o.type.name, o.get_raw_data())
            else: r[n] = bytes(sf.bytes)
    return e, r
e, avant = objets(src)
k = 0
for f in e.files.values():
    for sf in f.files.values():
        if hasattr(sf, "objects") and sf._enable_type_tree:
            sf._enable_type_tree = False; sf.mark_changed(); k += 1
if not k: print("deja sans types", src); sys.exit(0)
b = next(iter(e.files.values()))
open(dst, "wb").write(b.save(packer="original"))
_, apres = objets(dst)
assert avant == apres, "les objets different"
import os
print(os.path.basename(src), k, "fichier(s)", len(avant), "objets identiques", os.path.getsize(src), "->", os.path.getsize(dst))
