"""materials.py <output.json> <Broforce_Data>: for each texture (inner file, id), the shaders of the materials that use it, with their blending state."""
import sys,json,os,glob,collections,UnityPy
from UnityPy.files import SerializedFile
J=sys.argv[2]; fs=sorted(glob.glob(J+"/StreamingAssets/*.assetbundle"))+[J+"/"+x for x in ("resources.assets","sharedassets0.assets","sharedassets1.assets","globalgamemanagers.assets","Resources/unity_builtin_extra")]
SF={}
for f in fs:
    r=UnityPy.load(f).file
    for n,s in (getattr(r,"files",None) or {os.path.basename(f):r}).items():
        if isinstance(s,SerializedFile): SF[n.lower()]=s
def cible(n,p):
    if not p["m_PathID"]: return None
    if p["m_FileID"]==0: return n,p["m_PathID"]
    return SF[n].externals[p["m_FileID"]-1].path.split("/")[-1].lower(),p["m_PathID"]
sh={}
for n,s in SF.items():
    for o in s.objects.values():
        if o.type.name=="Shader":
            t=o.read_typetree()["m_ParsedForm"]; ps=[p["m_State"] for ss in t["m_SubShaders"][:1] for p in ss["m_Passes"] if p["m_Type"]==0]
            mel=[(int(p["rtBlend0"]["srcBlend"]["val"]),int(p["rtBlend0"]["destBlend"]["val"])) for p in ps]
            tags=dict(map(tuple,t["m_SubShaders"][0]["m_Tags"]["tags"])) if t["m_SubShaders"] else {}
            sh[(n,o.path_id)]=(t["m_Name"],mel,tags.get("QUEUE",tags.get("Queue","")),tags.get("RenderType",""))
use=collections.defaultdict(set); perdus=0
for n,s in SF.items():
    for o in s.objects.values():
        if o.type.name!="Material": continue
        t=o.read_typetree(); k=cible(n,t["m_Shader"]); x=sh.get(k)
        if x is None: perdus+=1; x=("?%s"%(k,),[],"","")
        for nom,e in t["m_SavedProperties"]["m_TexEnvs"]:
            c=cible(n,e["m_Texture"])
            if c: use["%s|%d"%c].add((x[0],str(x[1]),x[2],x[3],nom))
json.dump({k:sorted(v) for k,v in use.items()},open(sys.argv[1],"w"))
c=collections.Counter(u for v in use.values() for u in v)
print(len(use),"textures ; materiaux sans shader trouve",perdus)
if len(sys.argv)>3: [print(k,u) for u,k in c.most_common()]
