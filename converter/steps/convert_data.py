"""Converts ONE Broforce data file (Linux version, Unity 2017.4.7f1) for the Android / GLES2 player on the Vita.
Usage: convert_data.py <source> <output> [max side]. The source is never modified.
- platform 13 (Android); shaders GLCore -> GLES2; BC7 and RGBA32 -> DXT1 or DXT5 (RGBA4444 if a side is not a multiple of 4); BC6H -> RGBA32."""
import sys, os, json, collections
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
try: import astc_encoder
except ImportError:      # a clean Windows has no msvcp140.dll. The game has no ASTC picture, but without this module UnityPy decodes nothing
    import types; sys.modules["astc_encoder"] = types.ModuleType("astc_encoder")
import ctypes, numpy as np, UnityPy, blob_shader
from PIL import Image
from UnityPy.files import SerializedFile, BundleFile
from UnityPy.streams import EndianBinaryReader
src, dst = sys.argv[1:3]; COTE = int(sys.argv[3]) if len(sys.argv) > 3 else 4096
env = UnityPy.load(src); rac = env.file; st = collections.Counter()
bundle = rac if isinstance(rac, BundleFile) else None
sfs = [f for f in bundle.files.values() if isinstance(f, SerializedFile)] if bundle else [rac]
def ress(nom):
    if bundle:
        f = bundle.files[nom]; return bytes(f.bytes)
    return open(os.path.join(os.path.dirname(src), nom), "rb").read()
cache = {}
def image(o):
    im = o.read().image.convert("RGBA")
    return im
DXT = ctypes.CDLL(os.environ["BRO_DXT"]); USAGES = json.load(open(os.environ["BRO_MATERIALS"], encoding="utf-8"))
# shaders that never show the colour of a transparent pixel
SURS = {"Unlit/Depth Cutout With Image", "Unlit/Depth Cutout With ColouredImage", "Unlit/Depth Cutout With Image Parallax", "Unlit/Depth Cutout With ColouredImage No Fog",
        "Unlit/Depth Cutout Zwrite Off", "Particles/Alpha Blended", "Mobile/Particles/Alpha Blended", "Particles/Additive", "Mobile/Particles/Additive", "Unlit/Transparent", "Unlit/Transparent Cutout", "Legacy Shaders/Transparent/Diffuse"}
def format_dxt(a, cle, point, nom):
    """10 = DXT1 (opaque, or cut out sharply and only seen by safe shaders), 12 = DXT5."""
    al = a[..., 3]
    if al.min() >= 247: return 10
    u = USAGES.get(cle) or (nom.startswith("parallax") and [["Unlit/Depth Cutout With Image Parallax", "", "", "", "_MainTex"]])   # backgrounds placed by code
    franc = ((al > 8) & (al < 247)).sum() < (0.02 if "parallax" in nom.lower() else 0.001) * al.size   # backgrounds: 1 % of soft edges, cut by the shader
    return 10 if franc and point and u and all(x[0] in SURS and x[4] == "_MainTex" for x in u) else 12
# blurred pictures, or useless on the Vita (level editor), whose size the game does not read: divided by 2^n
# large backgrounds (every weather stays in memory): half the definition. The game sometimes computes with their size, so it does not change;
# the data hold the reduced picture, zeros, then MARQUE, which the loader recognises (glCompressedTexImage2D in loader/utils/glutil.c).
MARQUE = b"BROFORCE-DEMI-01"
def demi(nom, w, h): return min(w, h) >= 512 and w * h >= 1 << 21 and w % 8 == 0 and h % 8 == 0 and ("parallax" in nom.lower() or nom.startswith("Hudson"))
REDUITS = {"LevelEditorBackground": 4, "SphereBlur1": 1, "SphereBlur1 Pinch": 1, "HeatWobbleSphereBlur": 1}
def encode(im, dxt):
    # Unity stores the lines from bottom to top; dxt: 10, 12 or 0 (RGBA4444)
    a = np.ascontiguousarray(np.asarray(im.transpose(Image.FLIP_TOP_BOTTOM)))
    if dxt:
        o = np.zeros(im.width * im.height // (2 if dxt == 10 else 1), np.uint8)
        DXT.encoder(a.ctypes.data_as(ctypes.c_void_p), im.width, im.height, int(dxt == 12), o.ctypes.data_as(ctypes.c_void_p)); return o.tobytes()
    q = (a.astype(np.uint16) * 15 + 127) // 255
    return ((q[..., 0] << 12) | (q[..., 1] << 8) | (q[..., 2] << 4) | q[..., 3]).astype("<u2").tobytes()
noms = {id(f): n.lower() for n, f in bundle.files.items()} if bundle else {id(rac): os.path.basename(src).lower()}
for sf in sfs:
    sf._m_target_platform = 13; sf.mark_changed()
    neufs = {}
    for o in list(sf.objects.values()):
        n = o.type.name
        if n == "Shader":
            t = o.read_typetree()
            if blob_shader.GLCORE not in t["platforms"]: continue
            b, r, v = blob_shader.convertir(t); st["shaders"] += 1; st["programmes"] += b; st["refus"] += len(r); st["passes_vides"] += v
            o.save_typetree(t)
        elif n == "BuildSettings":
            t = o.read_typetree(); st["api_avant"] = str(t["m_GraphicsAPIs"]); t["m_GraphicsAPIs"] = [8]; o.save_typetree(t)   # OpenGLES2
        elif n == "InputManager":
            # axes read by Rewired on Android (Joy1-4, Axis1-28)
            t = o.read_typetree(); ax = t["m_Axes"]; noms = {a["m_Name"] for a in ax}
            for jy in range(1, 5):
                for k in range(1, 29):
                    if "Joy%dAxis%d" % (jy, k) in noms: continue
                    ax.append(dict(ax[0], m_Name="Joy%dAxis%d" % (jy, k), descriptiveName="", descriptiveNegativeName="", negativeButton="", positiveButton="",
                        altNegativeButton="", altPositiveButton="", gravity=0.0, dead=0.0, sensitivity=1.0, snap=False, invert=False, type=2, axis=k-1, joyNum=jy)); st["axes"] += 1
            o.save_typetree(t)
        elif n in ("MonoBehaviour", "PreloadData") and os.path.basename(src) == "sharedassets0.assets":
            # same list, without type description: PPtr = file (4 bytes) + object (8), lists preceded by their length
            d = o.get_raw_data()
            def nom_mb(x):
                r = x.get_raw_data(); k = int.from_bytes(r[28:32], "little"); return r[32:32+k] if x.type.name == "MonoBehaviour" and k < 80 else b""
            if n == "MonoBehaviour" and nom_mb(o) != b"ControllerDataFiles": continue
            cdf = next((x for x in sf.objects.values() if nom_mb(x) == b"ControllerDataFiles"), None)
            if cdf is None: continue
            r = cdf.get_raw_data() if n == "PreloadData" else d
            if "MANETTES0" not in globals():
                q = 32 + 20 + 12; nb = int.from_bytes(r[q:q+4], "little"); assert 100 < nb < 200, nb
                MANETTES0 = [r[q+4+12*i:q+16+12*i] for i in range(nb)]
                G0 = [x for x in MANETTES0 if x[:4] == bytes(4) and nom_mb(sf.objects[int.from_bytes(x[4:], "little", signed=True)]) == b"MicrosoftXbox360"]; assert len(G0) == 1
            if n == "MonoBehaviour":
                q = 64; o.set_raw_data(r[:q] + (1).to_bytes(4, "little") + G0[0] + r[q+4+12*len(MANETTES0):]); st["manettes_retirees"] = len(MANETTES0) - 1
            else:
                nb = int.from_bytes(d[4:8], "little") if int.from_bytes(d[:4], "little") == 0 else int.from_bytes(d[:4], "little"); q = 8 if int.from_bytes(d[:4], "little") == 0 else 4
                l = [d[q+12*i:q+12+12*i] for i in range(nb)]; jet = set(MANETTES0) - {G0[0]}; st["precharges_remplaces"] = sum(x in jet for x in l)
                o.set_raw_data(d[:q] + b"".join(G0[0] if x in jet else x for x in l) + d[q+12*nb:])
        elif n == "MonoBehaviour" and os.path.basename(src).startswith("scenesshared"):
            # Rewired keeps 150 controller models in memory (158,000 C# objects): only the one announced by the loader is used
            t = o.read_typetree()
            if t["m_Name"] != "ControllerDataFiles": continue
            g = [r for r in t["hardwareJoystickMaps"] if sf.objects[r["m_PathID"]].read_typetree()["m_Name"] == "MicrosoftXbox360"]
            assert len(g) == 1; st["manettes_retirees"] = len(t["hardwareJoystickMaps"]) - 1; GARDE = g[0]
            JETES = {r["m_PathID"] for r in t["hardwareJoystickMaps"]} - {g[0]["m_PathID"]}; t["hardwareJoystickMaps"] = g; o.save_typetree(t)
            for b in sf.objects.values():        # and the preload table of the bundle, which would load them anyway
                if b.type.name != "AssetBundle": continue
                u = b.read_typetree(); u["m_PreloadTable"] = [GARDE if x["m_FileID"] == 0 and x["m_PathID"] in JETES else x for x in u["m_PreloadTable"]]; b.save_typetree(u)
        elif n == "PlayerSettings":   # 32 bits, as on PC; otherwise the render targets are RGB565, without alpha
            t = o.read_typetree(); t["m_MTRendering"] = t["mobileMTRenderingBaked"] = False; t["androidBlitType"] = 1; t["use32BitDisplayBuffer"] = True; o.save_typetree(t); st["reglages_android"] = 1
        elif n == "GraphicsSettings":
            t = o.read_typetree(); l = t["m_ShaderDefinesPerShaderCompiler"]
            src_d = [x for x in l if x["shaderPlatform"] == 15]
            if src_d and not any(x["shaderPlatform"] == 5 for x in l): l.append(dict(src_d[0], shaderPlatform=5)); st["defines_gles2"] = 1; o.save_typetree(t)
        elif n == "Texture2D":
            t = o.read_typetree(); f, w, h = t["m_TextureFormat"], t["m_Width"], t["m_Height"]
            sd = t["m_StreamData"]; brut = None
            avant = sd["size"] or len(t["image data"]); st["tex_avant"] += avant; st["tex_n"] += 1
            if f in (3, 4, 5, 24, 25) and not t["m_IsReadable"] and w*h > 4096 or f in (24, 25):
                try: im = image(o)
                except Exception as e: st["tex_echec"] += 1; print("FAILED", t["m_Name"], f, repr(e)[:90]); im = None
                if im is not None:
                    for _ in range(REDUITS.get(t["m_Name"], 0)): im = im.resize((im.width//2, im.height//2), Image.BOX)
                    while max(im.size) > COTE: im = im.resize((max(1, im.width//2), max(1, im.height//2)), Image.BOX)
                    lisible = t["m_IsReadable"] or f == 24
                    dxt = 0 if lisible or im.width % 4 or im.height % 4 else format_dxt(np.asarray(im), "%s|%d" % (noms[id(sf)], o.path_id), t["m_TextureSettings"]["m_FilterMode"] == 0, t["m_Name"])
                    if lisible: brut = np.asarray(im.transpose(Image.FLIP_TOP_BOTTOM)).tobytes(); nf = 4
                    else: brut = encode(im, dxt); nf = dxt or 13; st["dxt%d" % nf] += 1
                    if dxt and demi(t["m_Name"], im.width, im.height):
                        p = encode(im.resize((im.width//2, im.height//2), Image.BOX), dxt); brut = p + bytes(len(brut) - len(p) - 16) + MARQUE; st["demi"] += 1
                    t.update(m_Width=im.width, m_Height=im.height, m_TextureFormat=nf, m_MipCount=1, m_CompleteImageSize=len(brut))
                    st["tex_conv"] += 1
            if brut is None and sd["size"]:
                nom = sd["path"].split("/")[-1]
                if nom not in cache: cache[nom] = ress(nom)
                brut = cache[nom][sd["offset"]:sd["offset"]+sd["size"]]
            if brut is not None: t["image data"] = b""; neufs[o.path_id] = (o, t, brut)
            st["tex_apres"] += len(brut) if brut is not None else len(t["image data"])
    # Unity 2017.4 for Android never finishes loading streamed textures: pixels are stored in the file
    for o, t, b in neufs.values():
        t["m_StreamData"] = dict(offset=0, size=0, path=""); t["image data"] = b; o.save_typetree(t)
if bundle:
    for nom in [n for n in bundle.files if n.endswith(".resS")]: del bundle.files[nom]
os.makedirs(os.path.dirname(dst), exist_ok=True)
open(dst, "wb").write(bundle.save(packer="lz4") if bundle else rac.save())
if st["tex_echec"]: sys.exit("%d pictures could not be converted" % st["tex_echec"])      # never deliver a game that is too big for the console
# read it again
e2 = UnityPy.load(dst); fm = collections.Counter(); mauvais = 0
for o in e2.objects:
    if o.type.name == "Shader": mauvais += o.read_typetree()["platforms"] != [5]
    if o.type.name == "Texture2D": fm[o.read_typetree()["m_TextureFormat"]] += 1
s2 = [f for f in e2.file.files.values() if isinstance(f, SerializedFile)] if bundle else [e2.file]
print(json.dumps(dict(fichier=os.path.basename(src), **st, objets=[sum(len(s.objects) for s in sfs), len(e2.objects)], plateformes=sorted({int(s._m_target_platform) for s in s2}), formats=dict(fm), shaders_non_convertis=mauvais, taille=[os.path.getsize(src), os.path.getsize(dst)])))
