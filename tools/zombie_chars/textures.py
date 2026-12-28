import os
import re

SUFFIXES = ("d", "n", "m", "e")

_VARIANT = re.compile(r"_(?:var|v)0*(\d+)$")
_LINE = re.compile(r"_line\d+")

_SHARED = (
    (re.compile(r"eyelash|lashes"), "chr_eyelashes_var01"),
    (re.compile(r"eyes?(_|$)"), "chr_eyes_var01"),
    (re.compile(r"teeth|tongue|mouthbag"), "chr_teeth_mouthbag"),
)

_MANUAL_ALIAS = {
    "fac006_char020": "dedsec_gentry",
    "lmb_sidney": "wolf_sidney",
    "rogue_ellis": "spy_ellis",
}

_PART_FALLBACK = (
    ("_alpha", ""),
    ("_static", ""),
    ("arm_skin", "skin"),
    ("body_skin", "skin"),
    ("headgear_on", "headgear"),
    ("headgear_off", "headgear"),
    ("visor_on", "visor"),
    ("visor_off", "visor"),
    ("goggles_off", "goggles"),
    ("helmet_base", "helmet"),
    ("helmet_crest", "helmet"),
    ("headgear_hair", "hair"),
    ("sideburns", "hair"),
    ("beard", "hair"),
    ("lenses", "gear"),
    ("isac", "gear"),
)


def canonical(stem):
    stem = stem.lower()
    m = _VARIANT.search(stem)
    if m:
        return "%s#%d" % (stem[:m.start()], int(m.group(1)))
    return stem


class TextureIndex:
    def __init__(self, images_root):
        self.root = images_root
        self.by_stem = {}
        self.by_canon = {}
        self.by_line = {}
        self.alias = dict(_MANUAL_ALIAS)
        for folder, _dirs, files in os.walk(images_root):
            leaf = os.path.basename(folder).lower()
            for name in sorted(files):
                if not name.lower().endswith(".png"):
                    continue
                stem = name[:-4].lower()
                path = os.path.join(folder, name)
                self.by_stem.setdefault(stem, path)
                base, _, suffix = stem.rpartition("_")
                if suffix in SUFFIXES:
                    self.by_canon.setdefault((canonical(base), suffix), path)
                    if _LINE.search(base):
                        key = canonical(_LINE.sub("", base)).split("#")[0]
                        self.by_line.setdefault(key, set()).add(base)
                m = re.match(r"chr_(fac\d+_char\d+)_", stem)
                if m and not leaf.startswith("fac"):
                    key = re.sub(r"_var\d+$", "", leaf)
                    self.alias.setdefault(key, m.group(1))

    def _set(self, base):
        out = {}
        canon = canonical(base)
        for s in SUFFIXES:
            p = self.by_canon.get((canon, s))
            if p:
                out[s] = p
        return out

    def candidates(self, material):
        base = re.sub(r"_mm$", "", material.lower())
        names = [base]
        for alias, code in self.alias.items():
            if "_" + alias + "_" in base:
                names.append(base.replace("_" + alias + "_", "_" + code + "_"))
        for name in list(names):
            for part, repl in _PART_FALLBACK:
                if part in name:
                    names.append(name.replace(part, repl).replace("__", "_"))
        for name in list(names):
            if _LINE.search(name):
                names.append(_LINE.sub("", name))
        out = []
        for name in names:
            out.append(name)
            if not _VARIANT.search(name):
                out.append(name + "_var01")
        return out

    def resolve(self, material):
        for base in self.candidates(material):
            found = self._set(base)
            if "d" in found:
                return found, base
        low = material.lower()
        for pattern, base in _SHARED:
            if pattern.search(low):
                found = {s: self.by_stem["%s_%s" % (base, s)] for s in SUFFIXES
                         if "%s_%s" % (base, s) in self.by_stem}
                if "d" in found:
                    return found, base
        for base in self.candidates(material):
            lines = self.by_line.get(canonical(base).split("#")[0])
            if lines:
                pick = sorted(lines)[0]
                found = self._set(pick)
                if "d" in found:
                    return found, pick
        return {}, None


def classify(material, mesh_name=""):
    low = (material + " " + mesh_name).lower()
    if "eyelash" in low or "lashes" in low:
        return "eyelash"
    if re.search(r"eyes?(_|$| )", low) or "eyeball" in low or "cornea" in low:
        return "eye"
    if "teeth" in low or "tooth" in low:
        return "teeth"
    if "tongue" in low:
        return "tongue"
    if "mouthbag" in low or "mouth_bag" in low:
        return "mouth"
    if "hair" in low or "beard" in low or "brow" in low or "fur" in low or "sideburn" in low:
        return "hair"
    if "alpha" in low or "glass" in low or "lens" in low or "visor" in low or "goggles" in low:
        return "glass"
    name = re.sub(r"_mm$", "", material.lower())
    if re.search(r"(^|_)(head|face)(_|$)", name):
        return "head"
    if re.search(r"(^|_)(skin|body_skin|arm_skin)(_|$)", name) or "_skin_" in name:
        return "skin"
    if "headgear" in low or "facemask" in low or "helmet" in low or "mask" in low:
        return "gear"
    if "body" in low or "arm" in low or "leg" in low or "hand" in low or "torso" in low or "neck" in low:
        return "body"
    return "gear"
