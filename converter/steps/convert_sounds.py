"""convert_sounds.py <original file> <converted file> <output>: PCM sounds -> ADPCM (4 times smaller), loaded on demand.
A sound whose content is not understood is kept as it is. Bundle: everything is in <output>. Plain file: <output> and its .resource next to it."""
import sys, os, struct, ctypes, collections, json, numpy as np, UnityPy
from UnityPy.files import SerializedFile, BundleFile
from UnityPy.streams import EndianBinaryReader
lib = ctypes.CDLL(os.environ["BRO_ADPCM"])
TETE = int(os.environ.get("TETE", 1))
def fsb_adpcm(d):
    m, ver, ns, th, tn, td, mode = struct.unpack("<4s6I", d[:28])
    if m != b"FSB5" or ver != 1 or ns != 1 or mode != 2: return None
    q = struct.unpack("<Q", d[60:68])[0]; c = {0: 1, 1: 2}.get(q >> 5 & 3); n = q >> 34; deb = 60 + th + tn
    if c is None or q & 1 or (q >> 7 & 0x7ffffff) or deb + n*2*c > len(d): return None
    blocs = -(-n // 64); o = ctypes.create_string_buffer(blocs*36*c); lib.encode(d[deb:deb+n*2*c], n, c, o, TETE)
    r = o.raw; r += bytes(-len(r) % 32)
    return d[:20] + struct.pack("<2I", len(r), 7) + d[28:deb] + r
def main(orig, src, dst):
    env = UnityPy.load(open(src, "rb").read()); rac = env.file; b = rac if isinstance(rac, BundleFile) else None; st = collections.Counter()
    sfs = [f for f in b.files.values() if isinstance(f, SerializedFile)] if b else [rac]; sources = {}; neuf = collections.defaultdict(bytearray)
    def lire(n):
        if n not in sources: sources[n] = bytes(b.files[n].bytes) if b else open(next(p for p in (os.path.join(os.path.dirname(x), n) for x in (orig,)) if os.path.exists(p)), "rb").read()
        return sources[n]
    for sf in sfs:
        for o in list(sf.objects.values()):
            if o.type.name != "AudioClip": continue
            t = o.read_typetree(); r = t["m_Resource"]; n = r["m_Source"].split("/")[-1]; d = lire(n)[r["m_Offset"]:r["m_Offset"]+r["m_Size"]]
            st["sons"] += 1; st["avant"] += len(d)
            if t["m_CompressionFormat"] == 0:
                e = fsb_adpcm(d)
                if e: d = e; t["m_CompressionFormat"] = 2; st["adpcm"] += 1
                else: st["gardes"] += 1
            if t["m_PreloadAudioData"] and t["m_LoadType"] != 2: t["m_PreloadAudioData"] = False; t["m_LoadInBackground"] = True; st["a_la_demande"] += 1
            z = neuf[n]; z.extend(bytes(-len(z) % 32)); r["m_Offset"] = len(z); r["m_Size"] = len(d); z.extend(d); st["apres"] += len(d); o.save_typetree(t)
    if not st["sons"]: print(os.path.basename(src), "aucun son"); return
    for n, z in neuf.items():
        if b:
            v = b.files[n]; e = EndianBinaryReader(bytes(z)); e.flags = getattr(v, "flags", 0); e.name = getattr(v, "name", n); b.files[n] = e; b.mark_changed()
        else: open(os.path.join(os.path.dirname(dst), n), "wb").write(z)
    x = b.save(packer="lz4") if b else rac.save(); open(dst + ".tmp", "wb").write(x); os.replace(dst + ".tmp", dst)
    print(json.dumps(dict(fichier=os.path.basename(src), **st)))
if __name__ == "__main__": main(*sys.argv[1:4])
