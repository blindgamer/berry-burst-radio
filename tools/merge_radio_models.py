#!/usr/bin/env python3
"""Merge the radio model research files into one clean list for the sound engine.

Reads every docs/radio_models/*.json and writes docs/radio_models_all.json (outside the folder, so researchers who
read every file in it never trip over the merged list):
- one spelling per brand (e.g. "Realistic" -> "Radio Shack (Realistic)")
- duplicates folded together (same brand + model, ignoring case, spaces, hyphens, dots and slashes), keeping
  every fact and every source
- placeholder entries dropped (catalog-number-only scanner rows with a generic name)
- "modern" (speakers, phones, earbuds) filed as type "speaker"

Usage: python3 -I tools/merge_radio_models.py   (prints counts per type and brand)
"""
import collections
import json
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SRC = os.path.join(ROOT, "docs", "radio_models")
OUT = os.path.join(ROOT, "docs", "radio_models_all.json")

BRAND_NAMES = {
    "realistic": "Radio Shack (Realistic)",
    "radioshack": "Radio Shack",
    "radio shack (realistic)": "Radio Shack (Realistic)",
    "ge": "General Electric",
    "general electric (ge)": "General Electric",
    "national panasonic": "National",
}
TYPE_NAMES = {"modern": "speaker"}
TYPES = {"clock", "transistor", "portable", "vintage", "boombox", "home", "weather", "car", "digital", "shortwave",
         "transceiver", "scanner", "speaker"}


def brand_of(b):
    b = (b or "").strip()
    return BRAND_NAMES.get(b.lower(), b)


def key_of(brand, model):
    return (brand.lower(), re.sub(r"[\s\-./]", "", (model or "").lower()))


def placeholder(it):
    name = (it.get("name") or "").lower()
    return "catalog number listed in manualslib" in name


def richness(it):
    return sum(1 for v in it.values() if v not in (None, "", [], {}))


def merge_into(base, extra):
    for k, v in extra.items():
        if v in (None, "", [], {}):
            continue
        if k in ("source", "source2", "moreSources", "files"):
            continue
        if k == "features":
            have = base.setdefault("features", [])
            for f in v:
                if f not in have:
                    have.append(f)
        elif k == "soundNotes":
            if v not in (base.get("soundNotes") or ""):
                base["soundNotes"] = (base.get("soundNotes", "") + " " + v).strip()
        elif base.get(k) in (None, "", [], {}):
            base[k] = v


def main():
    entries = collections.OrderedDict()
    dropped = 0
    files = sorted(f for f in os.listdir(SRC) if f.endswith(".json"))
    for f in files:
        with open(os.path.join(SRC, f)) as fh:
            items = json.load(fh)
        for it in items:
            if placeholder(it):
                dropped += 1
                continue
            it = dict(it)
            it["brand"] = brand_of(it.get("brand"))
            it["type"] = TYPE_NAMES.get(it.get("type"), it.get("type"))
            if it["type"] not in TYPES:
                print(f"  unknown type {it['type']!r}: {it['brand']} {it.get('model')} ({f})", file=sys.stderr)
            sources = [s for s in [it.pop("source", None), it.pop("source2", None)] if s]
            sources += [s for s in (it.pop("moreSources", None) or []) if s]
            k = key_of(it["brand"], it.get("model"))
            if k in entries:
                base = entries[k]
                kinds = {it["type"], base["type"]}
                if richness(it) > richness(base):  # keep the richer entry's wording, add the rest
                    it["sources"], it["files"] = base["sources"], base["files"]
                    merge_into(it, base)
                    entries[k] = base = it
                else:
                    merge_into(base, it)
                if kinds == {"scanner", "transceiver"}:
                    base["type"] = "scanner"  # the police-scanner research files it more exactly
                for s in sources:
                    if s not in base["sources"]:
                        base["sources"].append(s)
                if f not in base["files"]:
                    base["files"].append(f)
            else:
                it["sources"] = sources
                it["files"] = [f]
                entries[k] = it
    out = list(entries.values())
    with open(OUT, "w") as fh:
        json.dump(out, fh, indent=1, ensure_ascii=False)
        fh.write("\n")
    by_type = collections.Counter(e["type"] for e in out)
    brands = collections.defaultdict(collections.Counter)
    for e in out:
        brands[e["type"]][e["brand"]] += 1
    print(f"{len(out)} models ({dropped} placeholders dropped) from {len(files)} files -> {os.path.relpath(OUT, ROOT)}")
    for t, n in by_type.most_common():
        print(f"  {t}: {n} models, {len(brands[t])} brands")
    print(f"  {len({e['brand'] for e in out})} brands in all")


if __name__ == "__main__":
    main()
