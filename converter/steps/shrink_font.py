"""shrink_font.py <original bundle> <converted bundle> <characters.txt> [min size]: keeps in the large fonts the characters used by the game,
plus Latin, Greek, Cyrillic, kana and punctuation. The converted bundle is replaced."""
import sys,io,os,UnityPy
from fontTools import subset, ttLib
orig,conv,car=sys.argv[1:4]; MINI=int(sys.argv[4]) if len(sys.argv)>4 else 1000000
garde=set(map(ord,open(car,encoding="utf-8").read()))
for a,b in ((0x20,0x250),(0x2b0,0x530),(0x1e00,0x1f00),(0x2000,0x2070),(0x20a0,0x20c0),(0x2100,0x2200),(0x25a0,0x2670),(0x3000,0x3100),(0xff00,0xfff0)): garde|=set(range(a,b))
source={o.path_id:o for o in UnityPy.load(orig).objects if o.type.name=="Font"}
lire=lambda f: UnityPy.load(open(f,"rb").read())   # in memory: Windows cannot replace a file that is still open
env=lire(conv); n=0
for o in env.objects:
    if o.type.name!="Font": continue
    t=o.read_typetree(); d=source[o.path_id].read_typetree()["m_FontData"]
    brut=bytes(x&255 for x in d) if isinstance(d,(list,tuple)) else (d.encode("utf-8","surrogateescape") if isinstance(d,str) else bytes(d))
    if len(brut)<MINI: continue
    f=ttLib.TTFont(io.BytesIO(brut), recalcTimestamp=False); avant=set(f.getBestCmap())
    op=subset.Options(); op.name_IDs=["*"]; op.name_languages=["*"]; op.notdef_outline=True; op.layout_features=[]; op.hinting=True; op.recalc_bounds=False
    s=subset.Subsetter(op); s.populate(unicodes=garde&avant); s.subset(f); b=io.BytesIO(); f.save(b); b=b.getvalue()
    g=ttLib.TTFont(io.BytesIO(b)); apres=set(g.getBestCmap()); assert apres==garde&avant
    assert g["head"].unitsPerEm==ttLib.TTFont(io.BytesIO(brut))["head"].unitsPerEm and g["hhea"].ascent==f["hhea"].ascent
    t["m_FontData"]=[x-256 if x>127 else x for x in b] if isinstance(d,(list,tuple)) and d and min(d)<0 else (list(b) if isinstance(d,(list,tuple)) else (b.decode("utf-8","surrogateescape") if isinstance(d,str) else b))
    o.save_typetree(t); n+=1; print(t["m_Name"],type(d).__name__,len(brut),"->",len(b),"octets ;",len(avant),"->",len(apres),"caracteres ; demandes absents de la police",len(garde-avant))
if n:
    tmp=conv+".neuf"; open(tmp,"wb").write((env.file.save(packer="lz4") if hasattr(env.file,"files") else env.file.save())); a=lire(conv); b=lire(tmp)
    x={o.path_id:o for o in a.objects}; y={o.path_id:o for o in b.objects}; assert x.keys()==y.keys()
    dif=[p for p in x if bytes(x[p].get_raw_data())!=bytes(y[p].get_raw_data())]; print("objets",len(x),"modifies",len(dif)); assert len(dif)<=n
    os.replace(tmp,conv)
