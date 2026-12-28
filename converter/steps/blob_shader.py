"""Lecture / ecriture des blobs de shaders Unity 2017.4 (serialiseur 201708220)."""
import struct
from UnityPy.helpers.CompressionHelper import decompress_lz4, compress_lz4
import glsl_es100 as g
GLCORE, GLES20 = 15, 5
TYPES_GLCORE = (6, 7, 8)
ETAGES = ("progVertex", "progFragment", "progGeometry", "progHull", "progDomain")

def entree(d):
    version, typ = struct.unpack_from("<ii", d); p = 24
    n, = struct.unpack_from("<i", d, p); p += 4; mots = []
    for _ in range(n):
        l, = struct.unpack_from("<i", d, p); mots.append(d[p+4:p+4+l].decode()); p += 4 + (l+3 & ~3)
    l, = struct.unpack_from("<i", d, p)
    return dict(version=version, type=typ, tete=d[8:p], mots=mots, code=d[p+4:p+4+l], reste=d[p+4+(l+3 & ~3):])

def serialise(e):
    c = e["code"]
    return struct.pack("<ii", e["version"], e["type"]) + e["tete"] + struct.pack("<i", len(c)) + c + b"\0"*(-len(c) % 4) + e["reste"]

def convertir(arbre, validation=None):
    """Remplace les programmes GLCore par des programmes GLES2. Renvoie (nb traduits, [(raison, mots)])."""
    i = arbre["platforms"].index(GLCORE)
    o, c, d = arbre["offsets"][i], arbre["compressedLengths"][i], arbre["decompressedLengths"][i]
    brut = decompress_lz4(bytes(arbre["compressedBlob"])[o:o+c], d)
    n, = struct.unpack_from("<i", brut); sorties = []; bons = set(); rates = []
    utiles = {sp["m_BlobIndex"] for ss in arbre["m_ParsedForm"]["m_SubShaders"] for p in ss["m_Passes"] for et in ETAGES
              for sp in p[et]["m_SubPrograms"] if sp["m_GpuProgramType"] in TYPES_GLCORE}
    for k in range(n):
        off, lon = struct.unpack_from("<ii", brut, 4 + 8*k); b = brut[off:off+lon]
        if k not in utiles:
            sorties.append(b""); continue
        e = entree(b); assert serialise(e) == b, "entree mal relue"
        try:
            if e["code"]:
                t = g.programme(e["code"].decode("latin1"))
                if validation is not None: validation.append((arbre["m_ParsedForm"]["m_Name"], k, t))
                e["code"] = t.encode("latin1")
            e["type"] = GLES20; sorties.append(serialise(e)); bons.add(k)
        except g.NonTraduisible as x:
            rates.append((str(x), e["mots"])); sorties.append(b"")
    vides = 0
    for ss in arbre["m_ParsedForm"]["m_SubShaders"]:
        for p in ss["m_Passes"]:
            for et in ETAGES:
                avant = p[et]["m_SubPrograms"]
                p[et]["m_SubPrograms"] = [dict(sp, m_GpuProgramType=GLES20) for sp in avant
                                          if sp["m_GpuProgramType"] in TYPES_GLCORE and sp["m_BlobIndex"] in bons]
            vides += not p["progVertex"]["m_SubPrograms"] and p["m_Type"] == 0
    tete = 4 + 8*n; corps = b""; table = b""
    for b in sorties:
        table += struct.pack("<ii", tete + len(corps), len(b)); corps += b + b"\0"*(-len(b) % 4)
    neuf = struct.pack("<i", n) + table + corps; comp = compress_lz4(neuf)
    arbre.update(platforms=[GLES20], offsets=[0], compressedLengths=[len(comp)], decompressedLengths=[len(neuf)], compressedBlob=comp)
    return len(bons), rates, vides
