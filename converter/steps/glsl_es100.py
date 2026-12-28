"""GLSL 1.50 (sortie HLSLcc d'Unity pour OpenGL Core) -> GLSL ES 1.00 (Unity GLES2 / vitaGL)."""
import re

class NonTraduisible(Exception):
    pass

ETAGE = re.compile(r"#ifdef (VERTEX|FRAGMENT|GEOMETRY|HULL|DOMAIN)\n(.*?)\n#endif", re.S)
AIDES = {
    "trunc": "{t} vgl_trunc({t} x){{ return sign(x)*floor(abs(x)); }}\n",
    "roundEven": "{t} vgl_roundEven({t} x){{ return floor(x+0.5); }}\n",
}

def etage(nom, src):
    if nom not in ("VERTEX", "FRAGMENT"):
        raise NonTraduisible("etage " + nom)
    frag = nom == "FRAGMENT"
    src = re.sub(r"^\s*#(version|extension).*\n", "", src, flags=re.M)
    # light probe volumes: never active here, the branch reads unity_ProbeVolumeParams.x == 0
    src = re.sub(r"^\s*uniform\s+(?:\w+p\s+)?sampler3D\s+unity_ProbeVolumeSH;.*\n", "", src, flags=re.M)
    src = re.sub(r"\btexture\(\s*unity_ProbeVolumeSH\s*,", "vgl_sondeVide(", src)
    for motif, quoi in ((r"\bsampler3D\b", "sampler3D"), (r"\bsampler2DShadow\b|\bsamplerCubeShadow\b", "sampler*Shadow"),
                        (r"\btexelFetch\b|\btextureSize\b", "texelFetch"), (r"\bgl_(VertexID|InstanceID|FragDepth)\b", "variable GL3"),
                        (r"\bu(int|vec[234])\b", "entier non signe"), (r"layout\(std140\)", "bloc uniforme")):
        if re.search(motif, src):
            raise NonTraduisible(quoi)
    ext = []
    # qualificateurs
    src = re.sub(r"^\s*(?:flat |noperspective |centroid )*in\s+", "varying " if frag else "attribute ", src, flags=re.M)
    if frag:
        cibles = [int(n) for n in re.findall(r"^\s*layout\(location = (\d+)\) out .*?;", src, flags=re.M)]
        def sortie(m):
            t, v, n = m.group(2), m.group(3), int(m.group(1))
            if n == 0 and t == "vec4":
                return "#define %s gl_FragData[0]" % v
            if n == 0:
                raise NonTraduisible("sortie " + t)
            return "%s %s;" % (t, v)      # cibles multiples absentes de GLES2 : ecriture ignoree
        src = re.sub(r"^\s*layout\(location = (\d+)\) out\s+(?:\w+p\s+)?(\w+)\s+(\w+);", sortie, src, flags=re.M)
        if re.search(r"^\s*out\s", src, flags=re.M):
            raise NonTraduisible("sortie sans emplacement")
    else:
        src = re.sub(r"^\s*(?:flat |noperspective |centroid )*out\s+", "varying ", src, flags=re.M)
    # echantillonnage
    typ = {n: t for t, n in re.findall(r"uniform\s+(?:\w+p\s+)?(sampler\w+)\s+(\w+)", src)}
    def tex(m):
        f, s = m.group(1), m.group(2)
        t = typ.get(s)
        if t is None or t not in ("sampler2D", "samplerCube"):
            raise NonTraduisible("echantillonneur inconnu " + s)
        base = {"sampler2D": "texture2D", "samplerCube": "textureCube"}[t]
        if f == "texture":
            return "%s(%s" % (base, s)
        if f in ("textureLod", "textureGrad"):
            if frag:
                ext.append("GL_EXT_shader_texture_lod")
            return "%s%s%s(%s" % (base, f[7:], "EXT" if frag else "", s)
        if f == "textureProj" and t == "sampler2D":
            return "texture2DProj(" + s
        raise NonTraduisible(f)
    src = re.sub(r"\b(texture\w*)\(\s*(\w+)", tex, src)
    if re.search(r"\bdFd[xy]\b|\bfwidth\b", src):
        ext.append("GL_OES_standard_derivatives")
    # entiers
    src = src.replace("int(0xffffffffu)", "(-1)").replace("int(0xFFFFFFFFu)", "(-1)")
    src = re.sub(r"\bint\(u?vec\b", "int(vec", src)
    if re.search(r"0x[0-9a-fA-F]+u|\b\d+u\b|floatBitsTo|BitsToFloat|<<|>>|(?<!&)&(?!&)|(?<!\|)\|(?!\|)", src):
        raise NonTraduisible("operation binaire")
    aides = "vec4 vgl_sondeVide(vec3 p){ return vec4(0.0,0.0,0.0,1.0); }\n" if "vgl_sondeVide" in src else ""
    for f, corps in AIDES.items():
        if re.search(r"\b%s\(" % f, src):
            src = re.sub(r"\b%s\(" % f, "vgl_%s(" % f, src)
            aides += "".join(corps.format(t=t) for t in ("float", "vec2", "vec3", "vec4"))
    tete = "#version 100\n" + "".join("#extension %s : enable\n" % e for e in sorted(set(ext)))
    return tete + "precision highp float;\nprecision highp int;\n" + aides + src

def programme(code):
    etages = ETAGE.findall(code)
    if not etages:
        raise NonTraduisible("aucun etage")
    return "".join("#ifdef %s\n%s\n#endif\n" % (n, etage(n, s)) for n, s in etages)
