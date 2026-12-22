#!/usr/bin/env python3
"""Turn the radio model research into the sound engine's model table.

Reads docs/radio_models_all.json (written by tools/merge_radio_models.py; read only here) and writes
core/dsp_model_table.h: one data row per researched model, which voiceModel() in core/profiles.cpp turns into
a sound. Every value in a row comes from the research or from what is typical for the kind of radio; nothing
is written by hand per model.

Re-runnable:
- a model already in the table keeps its id, its place and its salts (tools/dsp_demo --fix-salts writes the
  salts), so saved settings and the sounds people know stay the same; new models are added at the end;
- a model that is the same radio as a hand-voiced one in core/profiles.cpp (same brand and model) is left
  to it; entries that look wrong (SKIP below) are left out; both are listed.

Usage:
  python3 -I tools/gen_model_table.py            write core/dsp_model_table.h and print a summary
  python3 -I tools/gen_model_table.py --check    print the summary only
  python3 -I tools/gen_model_table.py --show ID  print one row's facts and description
Then: make dsp-salts (separates any radios found too alike, regenerates the calibration table and runs the
checks), and rebuild the apps.
"""
import argparse
import collections
import json
import math
import os
import re
import sys
import unicodedata

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SRC = os.path.join(ROOT, "docs", "radio_models_all.json")
TABLE = os.path.join(ROOT, "core", "dsp_model_table.h")
PROFILES = os.path.join(ROOT, "core", "profiles.cpp")

CATEGORIES = ["vintage", "transistor", "clock", "portable", "boombox", "weather", "car", "home", "digital",
              "shortwave", "transceiver", "scanner", "modern"]
TYPE_NAMES = {"speaker": "modern"}

# Research entries that look wrong: left out and listed. (brand, model) -> why.
SKIP = {
    ("Sony", "ISF-C180"): "a misspelling of the ICF-C180, which is in the list",
    ("Sony", "CF-CD855L"): "looks like a misspelling of ICF-CD855L (Sony's CF- models are radio cassette "
                           "recorders); the ICF-CD855 and ICF-CD855V are in the list",
    ("Radio Shack", "PRO-26"): "the same scanner as the Radio Shack (Realistic) Pro-26, which has more facts",
    ("Radio Shack", "20-521"): "a catalog number: its name says it is the PRO-91, which is in the list",
}

# A research "family" with more models than this is a product line (Sony's 134 "Dream Machine" clock radios,
# Philips' "Clock radio"), not one design: its models are grouped by model number instead, so they do not all
# sound alike. So is a series named by its model-number prefix (Tecsun "PL": PL-380, PL-660, PL-880). The
# line's name still appears in the descriptions where it is a name.
LINE_MIN = 9


def is_line(name, models):
    if len(models) >= LINE_MIN:
        return True
    return not re.search(r"\d", name) and all(re.match(re.escape(name) + r"[\s-]?\d", m, re.I) for m in models)

# Bit names as in core/dsp_models.h.
B = dict(AM=1 << 0, FM=1 << 1, SW=1 << 2, LW=1 << 3, WX=1 << 4, Air=1 << 5, TV=1 << 6, HD=1 << 7, DAB=1 << 8,
         Sat=1 << 9, Net=1 << 10, BT=1 << 11, CB=1 << 12, SSB=1 << 13, NFM=1 << 14, Scan=1 << 15)
F = dict(Sync=1 << 0, DspNr=1 << 1, BassBoost=1 << 2, SoftMute=1 << 3, Earphone=1 << 4, Ported=1 << 5,
         HangAgc=1 << 6, ClockMotor=1 << 7, HiFi=1 << 8, Handheld=1 << 9, NarrowAm=1 << 10)
CAB = ["cabTypical", "cabPlastic", "cabWood", "cabBakelite", "cabMetal", "cabLeather", "cabRubber", "cabFabric",
       "cabDashboard", "cabConsole"]
PW = ["pwTypical", "pwMains", "pwBattery", "pwMainsBattery", "pwCar", "pwCrank"]
CK = ["ckTypical", "ckCrystal", "ckTube", "ckTransistor", "ckIC", "ckDSP"]

HAM_BRANDS = {"Yaesu", "Icom", "Kenwood", "Ten-Tec", "Elecraft", "Alinco", "Drake", "Collins", "Swan", "Heathkit",
              "Hallicrafters", "Hammarlund", "Johnson", "National", "JRC", "AOR", "Lowe", "Lafayette"}
CB_BRANDS = {"Cobra", "Galaxy", "President", "Pace", "Royce", "Midland"}
SCANNER_BRANDS = {"Electra Bearcat", "Regency", "Whistler", "GRE"}


# ---------------------------------------------------------------------------------------------- names, ids

def short_brand(b):
    """As shortBrand() in core/profiles.cpp."""
    if b == "General Electric":
        return "GE"
    m = re.fullmatch(r"Radio Shack \((.+)\)", b)
    return m.group(1) if m else b


def slug(s):
    s = unicodedata.normalize("NFKD", s).encode("ascii", "ignore").decode()
    s = s.replace("+", " plus ").replace("&", " and ")
    return re.sub(r"[^a-z0-9]+", "-", s.lower()).strip("-")


def model_key(m):
    k = re.sub(r"[\s\-./()]", "", (m or "").lower())
    return re.sub(r"^model(?=\d)", "", k)


def same_radio_key(brand, model):
    return (short_brand(brand).lower(), model_key(model))


def natural_key(s):
    return [(0, int(t), "") if t.isdigit() else (1, 0, t.lower()) for t in re.findall(r"\d+|\D+", s)]


# ------------------------------------------------------------------------------------- existing radios

def hand_voiced():
    """The hand-voiced radios in core/profiles.cpp: (id, category, brand, model)."""
    with open(PROFILES, encoding="utf-8") as f:
        text = f.read()
    out = []
    for chunk in text.split("add(B(")[1:]:
        m = re.match(r'\s*"([^"]+)",\s*"([^"]+)"', chunk)
        if not m:
            continue
        mk = re.search(r'\.make\("((?:[^"\\]|\\.)*)",\s*"((?:[^"\\]|\\.)*)"\)', chunk)
        out.append((m.group(1), m.group(2), mk.group(1) if mk else "", mk.group(2) if mk else ""))
    return out


def c_fields(line):
    """The initializers of a one-line {...} row, as source text."""
    p = line.find("{")
    if p < 0:
        return None
    fields, start, in_str, k = [], p + 1, False, p + 1
    while k < len(line):
        ch = line[k]
        if in_str:
            if ch == "\\":
                k += 1
            elif ch == '"':
                in_str = False
        elif ch == '"':
            in_str = True
        elif ch in ",}":
            fields.append(line[start:k].strip())
            start = k + 1
            if ch == "}":
                return fields
        k += 1
    return None


def c_unquote(s):
    if not (s.startswith('"') and s.endswith('"')):
        return None
    return re.sub(r'\\(.)', lambda m: {"n": "\n", "t": "\t"}.get(m.group(1), m.group(1)), s[1:-1])


def existing_rows():
    """Rows already in the table: id -> dict(order, brand, model, family, salt, vsalt)."""
    rows = {}
    if not os.path.exists(TABLE):
        return rows
    with open(TABLE, encoding="utf-8") as f:
        for line in f:
            if not line.lstrip().startswith('{"'):
                continue
            fl = c_fields(line)
            if not fl or len(fl) != 23:
                sys.exit(f"{TABLE}: a row does not have 23 fields: {line.strip()[:80]}")
            rows[c_unquote(fl[0])] = dict(order=len(rows), brand=c_unquote(fl[2]), model=c_unquote(fl[3]),
                                          family=c_unquote(fl[4]), salt=int(fl[18]), vsalt=int(fl[19]))
    return rows


# --------------------------------------------------------------------------------------------- facts

def norm_era(y):
    """The research year, tidied: "c. 2002 (manual print date)" -> "2002", "1955/56" -> "1955–56"."""
    if y is None:
        return ""
    s = str(y).strip()
    s = re.sub(r"\([^)]*\)", "", s).split(";")[0]
    s = re.sub(r"(?i)\b(c\.|ca\.|circa|about|approximately|approx\.)\s*", "", s)
    s = re.sub(r"(?i)\s+(or later|on|onward|onwards)$", "", s.strip())
    s = re.sub(r"(?i)\s*\b(estimated|est\.)$", "", s)
    s = s.replace("?", "").strip(" ,.")
    s = re.sub(r"(?<=[\ds])\s*[-/–]\s*(?=\d)", "–", s)
    s = re.sub(r"(?i)^to\s+(?=\d)", "until ", s)
    s = re.sub(r"\s+", " ", s).strip()
    return s if re.search(r"\b(18|19|20)\d\d", s) else ""


def era_words(era):
    if era.startswith("until "):
        return "made " + era
    def one(part):
        part = part.strip()
        if re.fullmatch(r"(early |mid-|late )?\d{4}s", part):
            return "the " + part
        return part
    parts = era.split("–")
    if len(parts) == 2:
        a, b = parts
        if re.fullmatch(r"\d{2}s?", b) and re.match(r"\d{4}", a):  # 1955–56, 1950s–60s
            b = a[:2] + b
        return f"from {one(a)} to {one(b)}"
    return "from " + one(era)


def texts(e, *keys):
    out = []
    for k in keys:
        v = e.get(k)
        if isinstance(v, list):
            out += [str(x) for x in v]
        elif v not in (None, ""):
            out.append(str(v))
    return out


def tok(rx, s, flags=0):
    return re.search(rx, s, flags) is not None


def bands_from(strings, t, modes_strings=()):
    """Band bits named in research strings (bands, names, circuit...)."""
    bits = 0
    for s in strings:
        l = s.lower()
        if tok(r"(?<![A-Za-z])(AM|MW)(?![A-Za-z])", s) or tok(r"\bmedium[- ]?wave\b|\bam\s*[/-]\s*fm\b|\bfm\s*[/-]\s*am\b", l):
            bits |= B["AM"]
        if tok(r"(?<![A-Za-z])(W?FM|RDS|RBDS)(?![A-Za-z])", s) or tok(r"\bfm\b", l):
            if t == "transceiver" and not tok(r"WFM|broadcast|stereo|8[78](\.\d)?-10[89]|7[56]-108|6[45]-108", s):
                bits |= B["NFM"]  # a two-way radio's FM
            else:
                bits |= B["FM"]
        if tok(r"(?<![A-Za-z])NFM(?![A-Za-z])", s):
            bits |= B["NFM"]
        if tok(r"(?<![A-Za-z])LW(?![A-Za-z])", s) or tok(r"\blong[- ]?wave\b", l):
            bits |= B["LW"]
        if tok(r"(?<![A-Za-z])SW\d?(?![A-Za-z])", s) or tok(r"\bshort[- ]?wave\b|\bworld[- ]?band\b|\bwwv\b|\bjjy\b", l) \
                or tok(r"receive [0-9.]+\s*(k?hz|mhz)?\s*-\s*[0-9.]+ ?mhz", l) and not tok(r"receive [0-9]{2,}", l):
            bits |= B["SW"]
        if tok(r"\bham\b.*\b(160|80|40|20|10)\s*(-|m\b)", l) or tok(r"\bham bands\b", l):
            bits |= B["SSB"] if t == "transceiver" else B["SW"]
        if tok(r"weather|noaa", l) or tok(r"(?<![A-Za-z])(WX|SAME)(?![A-Za-z])", s):
            bits |= B["WX"]
        if tok(r"(?<![A-Za-z])(TV\d?)(?![A-Za-z])", s) or tok(r"\btv (sound|audio)\b", l):
            bits |= B["TV"]
        if tok(r"HD Radio|(?<![A-Za-z])HD(?![A-Za-z])", s):
            bits |= B["HD"]
        if tok(r"DAB", s):
            bits |= B["DAB"]
        if tok(r"sirius|(?<![A-Za-z])XM(?![A-Za-z])|satellite|skyfi|starmate", l) or tok(r"(?<![A-Za-z])XM", s):
            bits |= B["Sat"]
        if tok(r"internet|wi-?fi|streaming|smart speaker|alexa|airplay|chromecast", l):
            bits |= B["Net"]
        if tok(r"bluetooth|aptx|ldac", l):
            bits |= B["BT"]
        if tok(r"(?<![A-Za-z])CB(?![A-Za-z])", s) or tok(r"citizens'? band|\b(23|40)[- ]channel", l):
            bits |= B["CB"]
        if tok(r"(?<![A-Za-z])SSB(?![A-Za-z])", s) or tok(r"single[- ]sideband", l):
            bits |= B["SSB"]
        if t == "transceiver" and (tok(r"\bfrs\b|\bgmrs\b|pmr446|walkie|two-way|2-way radio|family radio|marine|\bp25\b|"
                                       r"d-star|\bdmr\b|c4fm|nxdn|\b(2|6|1\.25)\s?m\b|\b70\s?cm\b|\bvhf\b|\buhf\b", l)):
            bits |= B["NFM"]
        if t in ("transceiver", "shortwave") and tok(r"scanner|scanning|trunk|monitor receiver|police|public service", l):
            bits |= B["Scan"]
        if t == "transceiver" and tok(r"^\s*(receive\s+)?[0-9]{2,4}(\.[0-9]+)?\s*-\s*[0-9]{2,4}\s*mhz", l):
            bits |= B["Scan"]
    for s in modes_strings:
        if tok(r"(?<![A-Za-z])SSB(?![A-Za-z])", s):
            bits |= B["SSB"]
        if tok(r"(?<![A-Za-z])AM(?![A-Za-z])", s):
            bits |= B["AM"]
        if tok(r"(?<![A-Za-z])(N?FM)(?![A-Za-z])", s) and t == "transceiver":
            bits |= B["NFM"]
        if tok(r"(?<![A-Za-z])WFM|FM stereo|FM broadcast", s):
            bits |= B["FM"]
    return bits


def parse_bands(e, t, name, brand_digital):
    """(bits the voicer uses, bits the research states)."""
    stated = bands_from(texts(e, "bands"), t, texts(e, "modes"))
    named = bands_from([name] + texts(e, "circuit", "family"), t)
    feat = 0
    for s in texts(e, "features"):
        l = s.lower()
        if tok(r"bluetooth|aptx|ldac", l):
            feat |= B["BT"]
        if tok(r"internet radio|wi-?fi", l):
            feat |= B["Net"]
        if tok(r"weather|noaa", l) or tok(r"(?<![A-Za-z])SAME(?![A-Za-z])", s):
            feat |= B["WX"]
        if tok(r"(?<![A-Za-z])SSB(?![A-Za-z])", s):
            feat |= B["SSB"]
        if tok(r"sync(hronous)?[ -]?am|am[ -]?sync", l) and "no sync" not in l:
            feat |= B["AM"]
        if tok(r"(?<![A-Za-z])RDS(?![A-Za-z])", s):
            feat |= B["FM"]
        if tok(r"(?<![A-Za-z])DAB", s):
            feat |= B["DAB"]
        if tok(r"HD Radio", s):
            feat |= B["HD"]
    model = e.get("model") or ""
    from_model = 0
    if t in ("digital", "clock", "portable") and tok(r"DAB", model):
        from_model |= B["DAB"]
    if t == "digital" and tok(r"HD(?![a-z])", model):
        from_model |= B["HD"]
    stated |= feat
    bits = stated | named | from_model
    # A DAB radio outside the digital kind is heard on FM, which DAB radios also receive.
    if (bits & B["DAB"]) and t != "digital" and not bits & (B["AM"] | B["FM"]):
        bits |= B["FM"]
    if bits & B["HD"]:
        bits |= B["FM"]
    if not bits & ~(B["Air"] | B["TV"]):
        bits |= typical_bands(e, t, name, brand_digital)
    return bits, stated | (named & ~0)


def typical_bands(e, t, name, brand_digital):
    model = e.get("model") or ""
    brand = e["brand"]
    l = (name + " " + model + " " + " ".join(texts(e, "family", "circuit"))).lower()
    if t == "vintage" or t == "transistor":
        return B["AM"]
    if t == "weather":
        return B["WX"] | B["AM"] | B["FM"]
    if t == "shortwave":
        return B["AM"] | B["FM"] | B["SW"]
    if t == "digital":
        return brand_digital.get(brand, B["DAB"] | B["FM"])
    if t == "transceiver":
        if re.match(r"(?i)pro-|bc\d|bcd\d", model) or brand in SCANNER_BRANDS:
            return B["Scan"]
        if re.match(r"(?i)trc-", model) or brand in CB_BRANDS:
            return B["CB"]
        if tok(r"talkabout|frs|gmrs|walkie|patrol", l):
            return B["NFM"]
        if brand in HAM_BRANDS or re.match(r"(?i)htx-", model):
            return B["SSB"] | B["AM"]
        return B["NFM"]
    if t == "modern":
        if tok(r"echo|homepod|nest|google home|sonos|smart|alexa|phone|galaxy|macbook|laptop|pixel", l):
            return B["Net"]
        return B["BT"]
    return B["AM"] | B["FM"]  # clock, portable, boombox, car, home


NUM_WORDS = {"a": 1, "an": 1, "one": 1, "single": 1, "two": 2, "twin": 2, "dual": 2, "pair": 2, "three": 3,
             "four": 4, "five": 5, "six": 6, "seven": 7, "eight": 8}


def parse_speakers(s, t):
    """-> dict(size_in, count, tweeters, ported, earphone, none_car, phrase)."""
    r = dict(size_in=0.0, count=0, tweeters=0, ported=False, earphone=False, none_car=False, phrase="",
             tweeter_phrase="")
    if not s:
        return r
    l = s.lower()
    if tok(r"passive (bass )?radiator|reflex|port(ed)?\b|air ports|bass port", l):
        r["ported"] = True
    if re.match(r"none\b|no internal speaker|external only", l):
        if tok(r"earbud|headphone", l):
            r["earphone"] = t != "vintage"
        elif tok(r"car|vehicle|head unit", l):
            r["none_car"] = True
        return r
    if tok(r"^(earbuds|in-ear|headphones)\b|^earbuds", l):
        r["earphone"] = t != "vintage"
        return r
    l = re.sub(r"[0-9./]+\s*(mm|in)\s*jacks?[^;,]*", " ", l)  # jacks say nothing about the speaker
    l = re.sub(r"(two )?[0-9.]+\s*mm jacks?[^;,]*", " ", l)
    l = re.sub(r"external[^;,]*", " ", l)
    l = re.sub(r"\(([0-9.]+)\s*(mm|cm)\)", " ", l)  # "4.5-inch (114 mm)"
    drivers = []  # (size inches, count, tweeter)
    for m in re.finditer(r"(?:(\d+|a|an|one|single|two|twin|dual|three|four|five|six|seven|eight)\s+)?"
                         r"(?:x\s*)?(\d+(?:\.\d+)?|\d/\d)\s*(?:-\s*)?(inch|in\b|\"|mm|cm)"
                         r"((?:\s+[a-z-]+){0,3})", l):
        cnt_s, num_s, unit, after = m.group(1), m.group(2), m.group(3), m.group(4)
        num = float(num_s.split("/")[0]) / float(num_s.split("/")[1]) if "/" in num_s else float(num_s)
        size = num / 25.4 if unit == "mm" else num / 2.54 if unit == "cm" else num
        if not 0.3 <= size <= 18:
            continue
        cnt = 1
        if cnt_s:
            cnt = int(cnt_s) if cnt_s.isdigit() else NUM_WORDS.get(cnt_s, 1)
        pre = l[max(0, m.start() - 6):m.start()]
        xm = re.search(r"(\d+)\s*x\s*$", pre)
        if xm:
            cnt = int(xm.group(1))
        tweeter = "tweeter" in after or "horn" in after
        drivers.append((size, cnt, tweeter, num, unit))
    oval = re.search(r"\b(\d)\s*x\s*(\d{1,2})\b(?!\s*(in|mm|cm|w))", l)
    if oval and int(oval.group(1)) >= 4 and int(oval.group(2)) > int(oval.group(1)):  # 6x9 car ovals
        drivers.append((math.sqrt(int(oval.group(1)) * int(oval.group(2))), 1, False, None, "oval"))
    mains = [d for d in drivers if not d[2]]
    if tok(r"tweeter|treble horn|electrostatic|2-way|3-way|woofer and", l):
        r["tweeters"] = 1
    if mains:
        big = max(mains, key=lambda d: d[0])
        r["size_in"] = round(big[0], 2)
        r["count"] = sum(d[1] for d in mains if abs(d[0] - big[0]) < 0.01)
        nm, unit = big[3], big[4]
        if unit == "oval":
            size_txt = f"{oval.group(1)} x {oval.group(2)} inch oval"
        elif unit in ("mm", "cm"):
            size_txt = f"{nm:g} {unit}"
        else:
            size_txt = f"{nm:g}-inch"
        word = "woofer" if tok(r"woofer", l) else "speaker"
        cnt = r["count"]
        lead = {1: "a", 2: "two", 3: "three", 4: "four"}.get(cnt, str(cnt))
        r["phrase"] = f"{lead} {size_txt} {word}{'s' if cnt > 1 else ''}"
        if r["tweeters"]:
            r["tweeter_phrase"] = "a tweeter" if not tok(r"tweeters", l) else "tweeters"
    else:
        m = re.search(r"\b(\d+)\s+(amplified )?speakers\b", l)
        if m:
            r["count"] = min(int(m.group(1)), 12)
        elif tok(r"\b(two|twin|dual|pair of|stereo) (built-in |small |front-facing |)?(speakers|drivers)\b", l):
            r["count"] = 2
        elif tok(r"\b(one|1|single|a) (internal |built-in |small |large |round |)?(speaker|driver)\b|built-in speaker", l):
            r["count"] = 1
    return r


def parse_power(e, t, bits):
    s = " ".join(texts(e, "power")).lower()
    if not s:
        return 0, ""
    s = re.sub(r"[^,;]*\b(backup|memory)\b[^,;]*", " ", s)  # a clock's memory battery does not play the radio
    crank = tok(r"crank|dynamo", s)
    solar = tok(r"solar", s)
    car = tok(r"\bcar\b|vehicle|mobile|automotive", s)
    mains = tok(r"mains|\bac\b|vac|v ac|\b(100|110|115|117|120|220|230|240)\s*v|wall|adapter|ac/dc|household|plug|"
                r"separate supply|power supply|\bpsu\b|supply", s)
    battery = tok(r"batter|\baa\b|\baaa\b|\b[cd] cells?\b|\bcells\b|rechargeable|li-?ion|lithium|nimh|dry", s)
    dc_only = tok(r"\d+(\.\d+)?\s*(-\s*\d+(\.\d+)?)?\s*v dc|v\s*dc", s) and not (mains or battery)
    if crank:
        return 5, "runs on a hand crank" + (" and solar power" if solar else "")
    if car or (dc_only and (t == "car" or bits & B["CB"])):
        return 4, "" if t == "car" else "runs on car power"
    if mains and battery:
        return 3, "runs on mains or batteries"
    if battery or (solar and not mains):
        return 2, "runs on batteries" if not solar else "runs on batteries and solar power"
    if mains or dc_only:
        return 1, "runs on mains power"
    return 0, ""


def parse_circuit(e, t):
    """-> (ck index, phrase for the description)."""
    s = " ".join(texts(e, "circuit"))
    l = s.lower()
    if not l:
        return 0, ""
    tubes = re.search(r"(\d+)[- ]?(vacuum )?(tubes?|valves?)\b", l)
    trans = re.search(r"(\d+)[- ]?transistors?\b", l)
    if tok(r"hybrid", l):
        return 3, "a hybrid tube-transistor circuit"
    if tok(r"\b(vacuum[- ]?tubes?|tubes?|valves?)\b", l) and not tok(r"nixie|picture tube", l):
        return 2, (f"{tubes.group(1)} tubes" if tubes else "")
    if tok(r"crystal (set|radio|detector)|galena|cat'?s[- ]whisker", l):
        return 1, ""
    if tok(r"(?<![A-Za-z])(DSP|SDR)(?![A-Za-z])|si47\d\d|software[- ]defined|direct sampling|digital signal processing", s + " " + l):
        return 5, ""
    if tok(r"(?<![A-Za-z])ICs?(?![A-Za-z])|integrated circuit|\bTDA\d|\bLA\d{3}|\bCXA\d|\bPLL\b|synthesi[sz]ed|"
           r"microprocessor|chip", s):
        return 4, ""
    if tok(r"transistor|solid[- ]state|germanium", l):
        return 3, (f"{trans.group(1)} transistors" if trans else "")
    return 0, ""


def parse_watts(e):
    for key in ("audioWatts", "amplifierWatts", "amplifier"):
        s = str(e.get(key) or "")
        if not s:
            continue
        l = s.lower()
        per = re.search(r"([0-9.]+)\s*(m?w|watts?)?\s*(rms\s*)?per channel", l)
        mult = re.search(r"(\d+)\s*x\s*([0-9.]+)\s*(m?w)", l)
        val, unit, txt = None, "w", ""
        if per:
            val, unit = float(per.group(1)), per.group(2) or "w"
            txt = f"{per.group(1)} watts per channel" if not unit.startswith("m") else f"{per.group(1)} mW per channel"
        elif mult:
            val, unit = float(mult.group(2)), mult.group(3)
            txt = f"{mult.group(1)} x {mult.group(2)} {'mW' if unit == 'mw' else 'W'}"
        else:
            m = next((x for x in re.finditer(r"([0-9]+(?:\.[0-9]+)?)\s*(mw|w|watts?)?\b", l)
                      if x.group(2) or key == "amplifierWatts"), None)
            if not m:
                continue
            val = float(m.group(1))
            unit = m.group(2) or "w"
            total = "total" in l
            if key == "amplifierWatts" and not m.group(2):
                txt = f"{m.group(1)} watts per channel"
            elif total:
                txt = f"{m.group(1)} W in all"
                val /= 2
            else:
                txt = f"{m.group(1)} {'mW' if unit == 'mw' else 'W'}"
        if val is None or val <= 0:
            continue
        if unit == "mw":
            val /= 1000.0
        if 0.02 <= val <= 2000:
            return round(val, 3), txt
    return 0.0, ""


def parse_am_khz(e, t, bits):
    """AM audio bandwidth from researched filter bandwidths (half the widest AM filter); SSB rigs: the SSB top."""
    am, ssb, audio = [], [], None
    for s in texts(e, "bandwidths"):
        l = s.lower()
        m = re.search(r"overall [0-9.]+\s*hz to ([0-9.]+)\s*khz", l)
        if m:
            audio = float(m.group(1))
            continue
        vals = [float(v) / (1000.0 if u == "hz" else 1.0)
                for v, u in re.findall(r"([0-9]+(?:\.[0-9]+)?)\s*(khz|hz)", l)]
        if not vals:
            continue
        if re.match(r"\s*(w?fm|aux|cw|fm narrow)", l):
            continue
        if re.match(r"\s*(ssb|am/ssb|ssb/cw|am narrow and ssb)", l):
            ssb += vals
            if l.startswith("am/ssb"):
                am += vals
        else:
            am += [v for v in vals if v >= 2.0]
    if t == "transceiver" and bits & B["SSB"]:
        return round(max(ssb) + 0.3, 2) if ssb else 0.0
    if audio:
        return round(min(audio, 7.0), 2)
    if am:
        return round(min(max(max(am) / 2.0, 1.8), 7.0), 2)
    return 0.0


def parse_cabinet(e, t, name):
    s = " ".join([name] + texts(e, "features", "family", "circuit")).lower()
    if tok(r"bakelite|catalin|phenolic", s):
        return 3, "a Bakelite cabinet" if "bakelite" in s else "a Catalin cabinet"
    if tok(r"\bconsole\b|radio-phonograph", s) and t in ("home", "vintage"):
        return 9, ""
    if tok(r"woodgrain|wood-grain|faux wood|wood-look|polystyrene|plastic|molded", s):
        return 1, ("a plastic cabinet" if tok(r"plastic", s) else "")
    if tok(r"\b(wood|wooden|walnut|mahogany|oak|teak|rosewood|veneer)\b", s):
        return 2, "a wooden cabinet"
    if tok(r"(metal|steel|alumin[iu]+m)\s+(cabinet|case|body|housing|enclosure|chassis)", s):
        return 4, "a metal case"
    if tok(r"leather", s):
        return 5, "a leather case"
    if tok(r"rubber|rugged|ip6[5-8]|ipx[5-8]|waterproof|weatherproof|shockproof", s):
        return 6, ""
    return 0, ""


def parse_features(e, t, name, spk):
    s_all = texts(e, "features", "modes", "family") + [name, str(e.get("soundNotes") or "")]
    l = " ".join(s_all).lower()
    bits, phrases = 0, []
    if tok(r"sync(hronous|hro)?[ -]?(am|detector|detection)|am[ -]?sync|synchro-am", l) and not tok(r"no sync", l):
        bits |= F["Sync"]
        phrases.append("a synchronous AM detector")
    if tok(r"\bdnr\b|dsp noise reduction|noise reduction dsp", l):
        bits |= F["DspNr"]
    if tok(r"mega ?bass|bass ?boost|bassup|super ?woofer|\bxbs\b|t-?bass|extra bass|power bass|bass enhance", l):
        bits |= F["BassBoost"]
        if not tok(r"mega bass", name.lower()):
            phrases.append("Mega Bass" if tok(r"mega ?bass", l) else "bass boost")
    if spk["ported"]:
        bits |= F["Ported"]
    if tok(r"soft[- ]?mute", l):
        bits |= F["SoftMute"]
    if spk["earphone"] or (t != "vintage" and tok(r"\b(earbuds?|airpods|earpods|in-ear|headset radio)\b", name.lower() + " " + (e.get("model") or "").lower())):
        bits |= F["Earphone"]
    if tok(r"hang agc|agc hang", l):
        bits |= F["HangAgc"]
    if t == "clock" and tok(r"synchronous motor|telechron|electric clock|analog clock|motor clock|flip (number|clock)", l):
        bits |= F["ClockMotor"]
    if t == "transceiver" and tok(r"handheld|hand-held|walkie|talkabout|\bfrs\b|\bgmrs\b|family radio|portable two-way|"
                                  r"portable scanner|handheld scanner|\bht\b|space patrol", l):
        bits |= F["Handheld"]
    if tok(r"tone control|bass and treble|bass/treble|treble control|tone switch", l):
        phrases.append("tone controls" if tok(r"bass and treble|bass/treble|separate bass", l) else "a tone control")
    if tok(r"\bcd player\b|\bcd\b", " ".join(texts(e, "features")).lower() + " " + name.lower()) and t in ("boombox", "clock", "portable", "car"):
        if not tok(r"\bcd\b", name.lower()):
            phrases.append("a CD player")
    elif tok(r"twin cassette|dual cassette|double cassette|twin-tape", l) and not tok(r"cassette", name.lower()):
        phrases.append("twin cassette decks")
    elif tok(r"cassette", " ".join(texts(e, "features")).lower()) and not tok(r"cassette", name.lower()):
        phrases.append("a cassette deck")
    return bits, phrases[:2]


def parse_agc(e):
    l = " ".join(texts(e, "features", "circuit", "soundNotes")).lower()
    return 0 if tok(r"\bno (avc|agc)\b", l) else -1


def voice_from_notes(e):
    """A few plain words about a model's sound in the research's sound notes, as voice adjustments."""
    notes = str(e.get("soundNotes") or "")
    words = []
    about_sound = r"\b(sound|sounds|sounding|audio|tone|treble|bass|voices?|vocals|speakers?|music|highs|mids|lows)\b"

    def said(rx):
        for sentence in re.split(r"[.;:]\s*", notes):
            if not re.search(about_sound, sentence, re.I) or re.search(r"display|\bled\b|lcd|screen|backlight|\blight\b",
                                                                        sentence, re.I):
                continue
            for m in re.finditer(rx, sentence, re.I):
                before = sentence[:m.start()]
                after = sentence[m.end():m.end() + 20]
                if re.search(r"\b(not|no|never|without|less|hardly)\b(\s+\w+){0,2}\s*$", before, re.I):
                    continue
                if re.match(r"\s*(cabinet|case|body|profile|design|plastic)", after):
                    continue
                return True
        return False
    if said(r"\b(boomy|bass-heavy|heavy bass|strong bass|deep bass|big bass|powerful bass|rich bass|plenty of bass|"
            r"full bass|thumping bass)\b"):
        words.append("bass+2")
    elif said(r"\b(thin|tinny|little bass|lacks bass|lack of bass|no bass|weak bass|bass-light|light bass)\b"):
        words.append("bass-2")
    if said(r"\b(bright|crisp|sharp treble|sparkling|tizzy)\b"):
        words.append("treble+1.5")
    elif said(r"\b(warm|mellow|muffled|dull|dark-sounding)\b"):
        words.append("treble-1.5")
    return ", ".join(words)


# ------------------------------------------------------------------------------------- family, kind

def derive_base(model):
    m = (model or "").strip()
    m = re.sub(r"\s*\([^)]*\)\s*$", "", m)          # "Echo (1st generation)" -> "Echo"
    m = re.sub(r"/\d{2,3}[A-Z]?$", "", m)            # Philips region codes: "AJ3231/12" -> "AJ3231"
    m2 = re.sub(r"(?<=\d)[A-Za-z]{1,3}$", "", m)       # letter versions: "7-4612A", "7-4612BKB" -> "7-4612"
    if m2 != m and len(re.sub(r"\D", "", m2)) >= 2:
        m = m2
    return m.strip(" -") or model


GENERIC = {"clock", "radio", "radios", "portable", "digital", "alarm", "stereo", "receiver", "tuner", "system",
           "synthesized", "synthesizer", "receivers", "radio-cassette", "boombox",
           "speaker", "speakers", "cassette", "recorder", "player", "pocket", "weather", "table", "tabletop", "dual",
           "electronic", "large", "display", "jumbo", "projection", "emergency", "solar", "hand", "crank",
           "multi-band", "multiband", "band", "world", "car", "home", "compact", "mini", "micro", "personal",
           "headset", "armband", "shower", "bike", "undercabinet", "kitchen", "programmable", "handheld",
           "desktop", "base", "mobile", "marine", "transceiver", "scanner", "scanning", "channel", "with", "and",
           "for", "the", "of", "in", "on", "dock", "docking", "wireless", "charging", "sound", "audio", "high",
           "performance", "long", "range", "family", "two-way", "service", "walkie-talkie", "monitor", "direct",
           "entry", "amateur", "combination", "console", "phonograph", "shelf", "bookshelf", "integrated",
           "amplifier", "quartz", "analog", "touch", "sensitive", "snooze", "nature", "sounds", "time", "set",
           "series", "model", "submersible", "watts", "sleep", "auto", "automatic", "mono", "radio-phonograph",
           "boombox", "jukebox", "battery", "receivers", "speakerphone", "telephone", "plug-and-play", "satellite",
           "internet", "smart", "wi-fi", "streaming", "network", "rechargeable", "waterproof",
           "flashlight", "light", "lamp", "sunrise", "wake", "wake-up", "projector", "travel", "mains", "dual-band",
           "triple", "band", "receiver/tuner", "tuner/amplifier", "detachable", "twin", "double", "front", "loading",
           "top", "vertical", "horizontal", "new", "classic", "vintage", "retro", "deluxe", "super", "ultra", "disc",
           "inch", "inches", "pll", "fm", "am", "clock-radio", "multi", "modern", "small", "big", "extra", "cathedral",
           "tombstone", "wooden", "wood", "splash-resistant", "water-resistant", "rugged", "sports", "weatherproof",
           "shockproof", "pocket-sized", "lcd", "led", "counter", "transistor", "transistors", "communications",
           "shortwave", "short-wave", "air", "operated", "powered", "self-powered", "multi-powered"}
LINE_GENERIC = {"series", "radio", "radios", "clock", "transistor", "receiver", "receivers", "stereo", "system",
                "tuner", "car", "line", "models", "model", "portable", "speaker", "speakers", "range", "family",
                "pocket"}
NOUNS = r"\b(radio|receiver|tuner|stereo|system|speaker|scanner|transceiver|boombox|recorder|player|walkie-talkie|" \
        r"set|console|phonograph|cb|earbuds|headphones|phone|laptop|monitor|clock|amplifier|jukebox|unit|walkman|" \
        r"weatheradio|cassette|radiogram|centre|center)s?\b"


def folded(s):
    """Letters and digits only, lower case, without accents: "Nürburg" and "Nurburg" -> "nurburg"."""
    return re.sub(r"[^a-z0-9]", "", unicodedata.normalize("NFKD", s).encode("ascii", "ignore").decode().lower())


def loose(s):
    """A pattern for s that ignores accents and spells a hyphen, space, dot or slash any of those ways (or
    leaves it out): the model "3-5265A" matches "3 5265A", "Nürburg" matches "Nurburg"."""
    out = []
    for ch in s:
        if ch in " -./":
            out.append(r"[\s./-]?")
        else:
            plain = unicodedata.normalize("NFKD", ch).encode("ascii", "ignore").decode()
            out.append("(?:%s|%s)" % (re.escape(ch), re.escape(plain)) if plain and plain != ch else re.escape(ch))
    return "".join(out)


def tidy_name(name, brand, model):
    """A research product name, reduced to what kind of radio it is: "FM/AM Clock Radio 7-4813A" ->
    "FM/AM clock radio"."""
    n = (name or "").strip()
    if not n:
        return ""
    digits = re.findall(r"\d+", model or "")
    if n.lower() == n and (n.startswith(brand.lower()[:6]) or (digits and all(re.search(r"\b" + d, n) for d in digits))):
        return ""  # a web page's slug ("general el 7 4817b")
    if re.search(r"(?i)\bswitch\b", n):  # a feature, not a product
        return ""
    quoted = re.findall(r'"([^"]+)"', n)
    n = re.sub(r'"[^"]*"', " ", n)
    n = re.sub(r"\([^)]*\)", " ", n)
    n = re.sub(r"(?i)\s+listed with .*$", "", n)
    brands = {brand, short_brand(brand)} | ({"Radio Shack", "RadioShack"} if brand.startswith("Radio Shack") else set())
    for b in sorted(brands, key=len, reverse=True):
        if len(b) >= 2:
            n = re.sub(r"(?i)(?<![A-Za-z0-9])" + re.escape(b) + r"(?![A-Za-z0-9])", " ", n)
    if model:
        n = re.sub(r"(?i)(?<![A-Za-z0-9])" + loose(model) + r"(?![A-Za-z0-9])", " ", n)
        base = derive_base(model)
        if len(base) >= 3:
            n = re.sub(r"(?i)(?<![A-Za-z0-9])" + re.escape(base) + r"[A-Za-z0-9/-]*", " ", n)
    n = re.sub(r"(?i)\b(ch|chassis|order)\s*=\s*\S+|\b(ch|chassis)\s+[A-Z0-9][\w.\-]*|\border\s+\d+\s+[A-Z]\s+\w+", " ", n)
    n = re.sub(r"(?i)^\s*(model|series [a-z])\b", " ", n)
    n = re.sub(r"^\s*(19|20)\d\d\s+", " ", n)
    n = re.sub(r"\s*/\s+|\s+/\s*", " ", n)
    n = re.sub(r"(\w)-\s+", r"\1 ", n)  # "CD Player- AM/FM"
    n = re.sub(r"\s+", " ", n).strip(" ,;:-/&")
    if "," in n and len(n) > 40:
        parts = [p.strip() for p in re.split(r",(?!\d)", n) if p.strip()]  # not "1,000 memories"
        with_noun = [p for p in parts if re.search(NOUNS, p, re.I)]
        n = (with_noun[-1] if with_noun else parts[0])
    def cap(w):  # "Clock", "Multi-band"
        return w[:1].isupper() and w[1:] == w[1:].lower()
    words, ws = [], n.split()
    for i, w in enumerate(ws):
        core = w.strip(",;:")
        nxt = ws[i + 1].strip(",;:") if i + 1 < len(ws) else ""
        part_of_name = cap(nxt) and nxt.lower() not in GENERIC and not w.endswith(",")  # "Shower Mate"
        if "/" in core and not part_of_name:  # "Portable/stereo", "TV/Weather/AM/FM"
            words.append("/".join(x.lower() if x.lower() in GENERIC and cap(x) else x for x in w.split("/")))
        elif core.lower() in GENERIC and (cap(core) or core.islower()) and not part_of_name:
            words.append(w.lower())
        else:
            words.append(w)
    # Ordinary words written with a capital in a product name ("Cassette Tape", "Dual Alarms"): lower case
    # when the research writes them in lower case elsewhere; names ("Superadio", "SmartSet") keep theirs.
    def plain(w):  # "Cassette", "Multi-Band", "Built-In": every part an ordinary word with a capital
        parts = w.strip(",;:").split("-")
        return all(cap(x) and x.lower() in COMMON_WORDS for x in parts) and \
            not set(parts) & NAME_WORDS.get(brand, set())
    words = [w.lower() if i > 0 and plain(w) else w for i, w in enumerate(words)]
    n = " ".join(words)
    fixes = {"am": "AM", "fm": "FM", "cd": "CD", "mp3": "MP3", "usb": "USB", "bluetooth": "Bluetooth",
             "wi-fi": "Wi-Fi", "wifi": "Wi-Fi", "lcd": "LCD", "led": "LED", "pll": "PLL", "dab": "DAB", "rds": "RDS"}
    n = re.sub(r"(?i)(?<![A-Za-z])(am|fm|cd|mp3|usb|bluetooth|wi-fi|wifi|lcd|led|pll|dab|rds)(?![A-Za-z])",
               lambda m: fixes[m.group(1).lower()], n)
    if len(n) > 60 and " with " in n:
        n = n.split(" with ")[0]
    n = re.sub(r"\s+with\s+[\d.,]+\S*(\s.*)?$", "", n)  # "with 1.8-Inch display", "with 1,000 memories"
    if quoted:
        n = (quoted[0].strip() + " " + n).strip()
    if not re.search(r"[A-Za-z]", n) or n.lower() in ("radio", "the radio"):
        return ""
    return n


def type_noun(t, bits_stated, ck, ft, kind_hint=""):
    if t == "vintage":
        return "crystal set" if ck == 1 else "transistor radio" if ck == 3 else "tube radio"
    if t == "transistor":
        return "transistor radio" if ck == 3 else "pocket radio"
    if t == "clock":
        return "clock radio"
    if t == "portable":
        return "portable radio"
    if t == "boombox":
        return "boombox"
    if t == "weather":
        return "weather radio"
    if t == "car":
        return "car radio"
    if t == "home":
        return "console stereo" if kind_hint == "console" else "home stereo"
    if t == "digital":
        if bits_stated & B["HD"]:
            return "HD Radio"
        if bits_stated & B["DAB"]:
            return "DAB radio"
        if bits_stated & B["Sat"]:
            return "satellite radio"
        if bits_stated & B["Net"]:
            return "internet radio"
        return "digital radio"
    if t == "shortwave":
        return "shortwave radio"
    if t == "transceiver":
        if bits_stated & B["CB"]:
            return "CB radio"
        if bits_stated & B["Scan"]:
            return "scanner"
        if bits_stated & B["SSB"]:
            return "ham transceiver"
        if bits_stated & B["NFM"]:
            return "two-way radio"
        return "transceiver"
    if t == "modern":
        if ft & F["Earphone"]:
            return "earphones"
        if bits_stated & B["Net"]:
            return "smart speaker"
        if bits_stated & B["BT"]:
            return "Bluetooth speaker"
        return "speaker"
    return "radio"


def article(phrase):
    w = phrase.split()[0] if phrase.split() else ""
    if re.match(r"(NOAA|SAME|S\.A\.M\.E|UHF|USB|UK)", w):  # said as words, or starting with "you"
        return "a"
    first = re.split(r"[/-]", w)[0]
    if re.fullmatch(r"[A-Z][A-Z0-9+]*", first) and len(first) <= 5:  # read letter by letter: "an FM/AM", "a DAB"
        return "an" if first[0] in "AEFHILMNORSX" else "a"
    if w[:1].isdigit():
        return "an" if re.match(r"(8|11|18)(\D|$)", w) else "a"
    if re.match(r"(?i)(one|uni|use|eu|ur)", w):
        return "a"
    return "an" if w[:1].lower() in "aeiou" else "a"


def join_and(items):
    items = [i for i in items if i]
    if len(items) <= 1:
        return "".join(items)
    last = ", and " if any(" and " in i for i in items) else " and "
    return ", ".join(items[:-1]) + last + items[-1]


BAND_WORDS = [("AM", "AM"), ("FM", "FM"), ("LW", "longwave"), ("SW", "shortwave"), ("WX", "the NOAA weather band"),
              ("Air", "the air band"), ("TV", "TV sound"), ("HD", "HD Radio"), ("DAB", "DAB"),
              ("Sat", "satellite radio"), ("Net", "internet radio"), ("BT", "Bluetooth"), ("CB", "CB"),
              ("SSB", "single sideband"), ("NFM", "two-way FM"), ("Scan", "the scanner bands")]


def band_phrase(bits, stereo, kind, e):
    already = kind.lower()
    raw = " ".join(texts(e, "bands", "modes"))
    words = []
    for key, word in BAND_WORDS:
        if not bits & B[key]:
            continue
        if key == "AM" and tok(r"(?<![A-Za-z])MW(?![A-Za-z])", raw) and not tok(r"(?<![A-Za-z])AM(?![A-Za-z])", raw):
            word = "medium wave"
        if key == "DAB" and "DAB+" in raw:
            word = "DAB+"
        if key == "FM" and stereo:
            word = "FM stereo"
        probe = {"AM": r"\bam\b|\bmw\b|medium wave", "FM": r"\bfm\b", "LW": r"\blw\b|long ?wave",
                 "SW": r"\bsw\b|short ?wave|world ?band", "WX": r"weather|noaa", "Air": r"\bair\b",
                 "TV": r"\btv\b", "HD": r"\bhd\b", "DAB": r"\bdab", "Sat": r"sirius|\bxm\b|satellite",
                 "Net": r"internet|wi-?fi", "BT": r"bluetooth", "CB": r"\bcb\b", "SSB": r"\bssb\b|sideband",
                 "NFM": r"two-way|\bfrs\b|\bgmrs\b|walkie", "Scan": r"scanner"}[key]
        if re.search(probe, already):
            continue
        words.append(word)
    return join_and(words[:5])


# ------------------------------------------------------------------------------------------- the rows

COMMON_WORDS, NAME_WORDS = set(), collections.defaultdict(set)


def learn_words(entries):
    """Words the research writes in lower case at least three times (plain English, not names), and the
    words of brands and product lines (always names)."""
    lower = collections.Counter()
    for e in entries:
        text = " ".join([e.get("name") or "", e.get("description") or "", e.get("soundNotes") or "",
                         " ".join(e.get("features") or [])])
        for w in re.findall(r"(?<![A-Za-z])[a-z][a-z-]+", text):
            lower[w] += 1
        for w in re.findall(r"[A-Za-z][\w]*", (e.get("brand") or "") + " " + (e.get("family") or "")):
            NAME_WORDS[e.get("brand")].add(w)
    COMMON_WORDS.update(w for w, n in lower.items() if n >= 3)


def build(entries, hand, existing):
    skipped, same_as_hand = [], []
    hand_ids = {h[0] for h in hand}
    hand_keys = {same_radio_key(h[2], h[3]): h[0] for h in hand if h[2]}

    # Families: research family, product lines split by model number, letter versions grouped.
    fam_models = collections.defaultdict(list)
    for e in entries:
        if e.get("family"):
            fam_models[(e["brand"], e["family"])].append(e["model"].strip())
    lines = {k for k, ms in fam_models.items() if is_line(k[1], ms)}
    model_family = {}
    for e in entries:
        f = e.get("family")
        if f and (e["brand"], f) not in lines:
            model_family[(e["brand"], model_key(e["model"]))] = f

    def family_of(e):
        f = e.get("family") or ""
        if f and (e["brand"], f) not in lines and not (f == "Dream Machine" and not dream_ok(e)):
            return f
        base = derive_base(e["model"])
        return model_family.get((e["brand"], model_key(base)), base)

    # What a digital radio of each brand usually receives, for digital radios with no stated band.
    votes = collections.defaultdict(collections.Counter)
    for e in entries:
        if TYPE_NAMES.get(e["type"], e["type"]) != "digital":
            continue
        stated = bands_from(texts(e, "bands") + [e.get("name") or "", e.get("model") or ""] + texts(e, "circuit"), "digital")
        for k in ("HD", "DAB", "Sat", "Net"):
            if stated & B[k]:
                votes[e["brand"]][k] += 1
    typical_digital = {"HD": B["HD"] | B["AM"] | B["FM"], "DAB": B["DAB"] | B["FM"], "Sat": B["Sat"], "Net": B["Net"]}
    brand_digital = {b: typical_digital[c.most_common(1)[0][0]] for b, c in votes.items()}

    rows = []
    for e in entries:
        brand, model = e.get("brand") or "", (e.get("model") or "").strip()
        t = TYPE_NAMES.get(e.get("type"), e.get("type"))
        if (brand, model) in SKIP:
            skipped.append((brand, model, SKIP[(brand, model)]))
            continue
        if t not in CATEGORIES or not brand or not model:
            skipped.append((brand, model, f"no brand, model or known type ({e.get('type')!r})"))
            continue
        k = same_radio_key(brand, model)
        if k in hand_keys:
            same_as_hand.append((brand, model, hand_keys[k]))
            continue
        # A police scanner is parsed and voiced as a transceiver-type receiver, then filed under Police Scanners.
        if t == "scanner" and not bands_from(texts(e, "bands"), "transceiver", texts(e, "modes")) & B["Scan"]:
            e = dict(e)
            e["bands"] = list(e.get("bands") or []) + ["scanner"]
        rows.append(make_row(e, "transceiver" if t == "scanner" else t, family_of(e), brand_digital))
    # A family is one design of one kind: one that spans kinds (a pocket and a table Patrolman) is one per kind.
    kinds = collections.defaultdict(set)
    for r in rows:
        kinds[(r["brand"], r["family"])].add(r["type"])
    for r in rows:
        if len(kinds[(r["brand"], r["family"])]) > 1:
            r["family"] = f"{r['family']} {r['type']}"

    # Police Scanners: researched scanners, transceiver-type radios whose main band is the scanner band (as
    # core/profiles.cpp picks it: SSB, then CB, then the scanner bands), and the rest of their families (Electra's
    # Bearcat III is a scanner like the Bearcat 101 and 210, though its facts don't say so).
    def is_scanner(r):
        return r["research"].get("type") == "scanner" or (
            r["type"] == "transceiver" and r["bands"] & B["Scan"] and not r["bands"] & (B["SSB"] | B["CB"]))
    scanner_families = {(r["brand"], r["family"]) for r in rows if is_scanner(r) and r["family"]}
    for i, r in enumerate(rows):
        if r["type"] != "transceiver":
            continue
        if is_scanner(r) or (r["brand"], r["family"]) in scanner_families:
            if not r["bands"] & B["Scan"]:  # say so in its description too
                e = dict(r["research"])
                e["bands"] = list(e.get("bands") or []) + ["scanner"]
                r = rows[i] = make_row(e, "transceiver", r["family"], brand_digital)
            r["type"] = "scanner"

    # Ids: kept for models already in the table; new ones from brand and model, never a hand-voiced id.
    by_key = {same_radio_key(v["brand"], v["model"]): i for i, v in existing.items()}
    taken = set(hand_ids)
    for r in rows:
        old = by_key.get(same_radio_key(r["brand"], r["model"]))
        if old and old not in taken:
            r["id"], r["old"] = old, existing[old]
            taken.add(old)
    for r in sorted((r for r in rows if "id" not in r), key=lambda r: (CATEGORIES.index(r["type"]),
                    r["brand"].lower(), natural_key(r["model"]))):
        bs, ms = slug(short_brand(r["brand"])), slug(r["model"])
        if ms.startswith(bs + "-"):
            ms = ms[len(bs) + 1:]
        base = (bs + "-" + ms)[:56].rstrip("-")
        cand, n = base, 2
        while cand in taken:
            cand, n = f"{base}-{n}", n + 1
        r["id"] = cand
        taken.add(cand)

    # Salts: a model keeps its own; a family keeps the one its rows already had.
    fam_salt = {}
    for r in rows:
        if "old" in r:
            fam_salt.setdefault((r["brand"], r["family"]), r["old"]["salt"])
    for r in rows:
        r["salt"] = fam_salt.get((r["brand"], r["family"]), 0) if r["family"] else (r["old"]["salt"] if "old" in r else 0)
        r["vsalt"] = r["old"]["vsalt"] if "old" in r else 0

    # Order: rows already in the table where they were (the salt checks re-roll the newer of two radios),
    # then new ones by kind, brand and model number.
    rows.sort(key=lambda r: (0, r["old"]["order"]) if "old" in r else
              (1, CATEGORIES.index(r["type"]), r["brand"].lower(), natural_key(r["model"])))
    dropped = [i for i in existing if i not in {r["id"] for r in rows}]
    return rows, skipped, same_as_hand, dropped


def display_name(brand, model):
    """What the app calls a researched model (core/profiles.cpp does the same): the short brand and the model,
    without saying the brand twice ("Google Home", not "Google Google Home"; "Electra Bearcat 101")."""
    words = short_brand(brand).split()
    if words and re.match(re.escape(words[-1]) + r"(?![A-Za-z0-9])", model, re.I):
        return " ".join(words[:-1] + [model])
    return " ".join(words + [model])


def dream_ok(e):
    return e["brand"] == "Sony" and (e.get("model") or "").upper().startswith("ICF-C")


def make_row(e, t, family, brand_digital):
    brand, model = e["brand"], e["model"].strip()
    name = e.get("name") or ""
    if not dream_ok(e):
        name = re.sub(r"(?i)\bdream machine\b", " ", name).strip()
    era = norm_era(e.get("year"))
    bits, stated = parse_bands(e, t, name, brand_digital)
    spk = parse_speakers(e.get("speakers") or "", t)
    pw, power_phrase = parse_power(e, t, bits)
    ck, circuit_phrase = parse_circuit(e, t)
    cab, cab_phrase = parse_cabinet(e, t, name)
    if spk["none_car"]:
        spk["size_in"] = spk["size_in"] or 6.0
    ft, feature_phrases = parse_features(e, t, name, spk)
    watts, watts_phrase = parse_watts(e)
    am_khz = parse_am_khz(e, t, bits)
    if e.get("stereo") is True:
        stereo = 1
    elif e.get("stereo") is False:
        stereo = 0
    elif tok(r"\bstereo\b", name.lower()) and not tok(r"stereo (jack|headphone|earphone)", name.lower()):
        stereo = 1
    else:
        y = int(re.search(r"\d{4}", era).group(0)) if re.search(r"\d{4}", era) else 0
        stereo = 1 if t in ("boombox", "home") or (t == "car" and (y == 0 or y >= 1970)) else 0
    # The description: what it is, then what the research says about it.
    kind = tidy_name(name, brand, model)
    kind_from_name = bool(kind)
    line = e.get("family") or ""
    line_name = re.sub(r"\s*\([^)]*\)", "", line).strip()
    noun = type_noun(t, stated, ck, ft, "console" if cab == 9 else "")
    if not kind:
        kind = noun
    elif not re.search(NOUNS, kind, re.I):
        last, first = kind.split()[-1].lower(), noun.split()[0].lower()
        has_band = re.search(r"(?<![A-Za-z])(AM|FM|MW|LW|SW\d?|DAB\+?|HD|TV\d*|NOAA|AIR)(?![a-z])", kind)
        if last == first:  # "8 transistor" + "transistor radio", "DAB" + "DAB radio"
            kind = kind + noun[len(first):]
        elif has_band and t in ("digital", "shortwave", "transistor", "portable", "vintage", "weather"):
            kind = kind + " radio"
        else:
            kind = kind + " " + noun
    display = display_name(brand, model)
    if (line_name and re.search(r"[a-z]", line_name) and not re.search(r"\d", line_name)
            and folded(line_name) not in folded(kind + display + brand)
            and not set(w.lower() for w in re.findall(r"[A-Za-z]+", line_name)) & LINE_GENERIC
            and (line_name != "Dream Machine" or dream_ok(e))):
        kind = line_name + " " + kind
    s1 = f"Modeled on the {display}, {article(kind)} {kind}" + (f" {era_words(era)}" if era else "") + "."
    verbs = []
    bp = band_phrase(stated, stereo and e.get("stereo") is True, kind if kind_from_name else "", e)
    if bp:
        verbs.append("receives " + bp)
    has = [p for p in [spk["phrase"], spk["tweeter_phrase"], circuit_phrase, cab_phrase] + feature_phrases if p]
    if has:
        verbs.append("has " + join_and(has[:3 + bool(spk["tweeter_phrase"])]))
    if watts_phrase:
        verbs.append("delivers " + watts_phrase)
    if power_phrase and not tok(r"crank|solar|batter", kind.lower()):
        verbs.append(power_phrase)
    desc = s1 + (" It " + join_and(verbs) + "." if verbs else "")
    return dict(type=t, brand=brand, model=model, family=family, era=era, bands=bits, stereo=stereo,
                speaker_in=spk["size_in"], speakers=min(spk["count"], 12), tweeters=spk["tweeters"], cabinet=cab,
                power=pw, circuit=ck, watts=watts, am_khz=am_khz, agc=parse_agc(e), features=ft,
                voice=voice_from_notes(e), desc=desc, research=e)


# --------------------------------------------------------------------------------------------- output

def c_str(s):
    return '"' + s.replace("\\", "\\\\").replace('"', '\\"').replace("\n", " ") + '"'


def c_float(x):
    s = f"{x:.3f}".rstrip("0")
    return (s + "0" if s.endswith(".") else s) + "f"


def bits_expr(v, names, prefix):
    if not v:
        return "0"
    return " | ".join(prefix + k for k, b in names.items() if v & b)


def row_line(r):
    f = [c_str(r["id"]), c_str(r["type"]), c_str(r["brand"]), c_str(r["model"]), c_str(r["family"]), c_str(r["era"]),
         bits_expr(r["bands"], B, "b"), str(r["stereo"]), c_float(r["speaker_in"]), str(r["speakers"]),
         str(r["tweeters"]), CAB[r["cabinet"]], PW[r["power"]], CK[r["circuit"]], c_float(r["watts"]),
         c_float(r["am_khz"]), str(r["agc"]), bits_expr(r["features"], F, "ft"), str(r["salt"]), str(r["vsalt"]),
         c_str(r["voice"]), '""', c_str(r["desc"])]
    return "    {" + ", ".join(f) + "},"


HEADER = """// Internal: the researched radio models, one data row each (see ModelRow in dsp_models.h for the columns
// and voiceModel() for how a row becomes a sound). Written by tools/gen_model_table.py from
// docs/radio_models_all.json: only facts the research supports; 0, -1 or "" where it says nothing (the voicer
// then uses what is typical for the type and era). Nothing per model is code. Included by core/profiles.cpp only.
//
// Do not edit by hand: change the research and run python3 -I tools/gen_model_table.py, then make dsp-salts.
// An id never changes once released (saved settings use it). salt / vsalt: written by tools/dsp_demo
// --fix-salts (make dsp-salts) and kept by the generator; see dsp_models.h.
#pragma once
#include "dsp_models.h"

namespace wd {
namespace dsp {

// clang-format off
static const ModelRow kModelRows[] = {
// id, type, brand, model, family, era, bands, stereo, speaker in, speakers, tweeters, cabinet, power, circuit,
//   watts, AM kHz, agc, features, salt, vsalt, voice, name, description
"""
FOOTER = """    {nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, 0, 0, 0.0f, 0, 0, 0, 0, 0, 0.0f, 0.0f, -1, 0, 0, 0, nullptr, nullptr, nullptr},
};
// clang-format on

}  // namespace dsp
}  // namespace wd
"""


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--check", action="store_true", help="print the summary; write nothing")
    ap.add_argument("--show", metavar="ID", help="print one row's facts and description")
    args = ap.parse_args()
    with open(SRC, encoding="utf-8") as f:
        entries = json.load(f)
    learn_words(entries)
    hand = hand_voiced()
    existing = existing_rows()
    rows, skipped, same, dropped = build(entries, hand, existing)
    ids = [r["id"] for r in rows]
    assert len(ids) == len(set(ids)) and not set(ids) & {h[0] for h in hand}, "duplicate id"
    if args.show:
        for r in rows:
            if r["id"] == args.show or r["model"] == args.show:
                rr = dict(r)
                rr.pop("old", None)
                research = rr.pop("research")
                print(json.dumps(research, ensure_ascii=False, indent=1))
                print(row_line(rr))
        return
    if not args.check:
        tmp = TABLE + ".tmp"
        with open(tmp, "w", encoding="utf-8") as f:
            f.write(HEADER)
            for r in rows:
                f.write(row_line(r) + "\n")
            f.write(FOOTER)
        os.replace(tmp, TABLE)
    by_type = collections.Counter(r["type"] for r in rows)
    by_brand = collections.Counter(r["brand"] for r in rows)
    new = sum(1 for r in rows if "old" not in r)
    print(f"{len(rows)} researched models ({new} new) {'would be written' if args.check else 'written'} to "
          f"{os.path.relpath(TABLE, ROOT)}, from {len(entries)} research entries")
    for t in CATEGORIES:
        print(f"  {t}: {by_type[t]}")
    print("  top brands: " + ", ".join(f"{b} {n}" for b, n in by_brand.most_common(20)))
    fams = collections.Counter((r["brand"], r["family"]) for r in rows if r["family"])
    print(f"  {len(fams)} families, {sum(1 for n in fams.values() if n > 1)} with more than one model; "
          f"{sum(1 for r in rows if r['era'])} with a year, {sum(1 for r in rows if r['voice'])} with voice words "
          "from their sound notes")
    if same:
        print(f"  {len(same)} already in the catalog as hand-voiced radios (kept as they are):")
        for b, m, i in same:
            print(f"    {b} {m} -> {i}")
    if skipped:
        print(f"  {len(skipped)} left out:")
        for b, m, why in skipped:
            print(f"    {b} {m}: {why}")
    if dropped:
        print(f"  {len(dropped)} rows no longer in the research were removed: " + ", ".join(dropped))


if __name__ == "__main__":
    main()
