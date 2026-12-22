#!/usr/bin/env python3
"""Build Berry Burst Radio's own station list: stations the Radio Browser directory doesn't have.

Radio Browser (radio-browser.info), where the app finds most stations, is missing many US broadcast stations,
for example Tampa's WiLD 94.1 (WLLD) and many iHeart stations. This tool gathers them from:
- iHeartRadio's public station lists: the United States (state by state), Mexico, Canada, Australia and New
  Zealand. iHeart lists its own stations and many partners' (Beasley, Cox, Audacy, Cumulus, public radio...).
- NOAA Weather Radio streams from WXRadio.org (wxradio.us), whose terms allow direct listening by end users,
  which is what the app does (it never relays a stream). Weatheradio Canada was shut down in 2026; none is
  listed there.
- More NOAA Weather Radio streams, from volunteers who put their weather radios online:
  * GWES WeatherRadio (weatherradio.org, the Global Weather & EAS Society), through its open API
    (icestats.weatherradio.org lists the live streams), which it offers for building on. Its transmitter list
    (transmitters.weatherradio.org: every NWR transmitter, its town, frequency and counties) names them all.
  * weatherUSA (weatherusa.net/radio and its list, api.weatherusa.net/v1/wxradio): its own streams and the
    volunteers' streams it links to. Its terms allow personal, non-commercial use that doesn't burden its
    network: the app plays only the stream a listener picks, and its streams are tested one at a time and
    never scanned. A volunteer's home server that weatherUSA relays is reached through weatherUSA's relay.
  * Volunteers' own Icecast servers (Bemidji Weather, WXStream, Hersey Weather and others): their public
    status lists every stream they carry.
  * Weather radio streams in the Icecast directory (dir.xiph.org) and on broadcast-weather.net's list.
  Broadcastify's weather feeds are left out: its feeds are only for licensed apps.
- Internet-only stations, made for the internet and on no transmitter: laut.fm's stations (its public API),
  SomaFM's channels and streams listed in the Icecast directory (dir.xiph.org), leaving out broadcast stations,
  police and fire scanner feeds and weather radio. Their ids start with the source's name ("lautfm-",
  "somafm-", "icecast-"): the app's scanner (core/stream_scanner.cpp) uses it to find a stream that stops.
  These stay in even when Radio Browser has them too (the Internet Radio page lists them all); the flags field
  says so, and mixed lists then show Radio Browser's entry.
- Stations added by hand (tools/added_stations.json): ones the app's user asked for, from their playlists and
  pages (college football networks, North Pole Radio and more), and weather radio streams the lists above lack.
  Each stays on the list even when its stream doesn't answer when tested; it is left out only when Radio
  Browser or one of the lists above already has the same stream. Ids start with "add-" (weather radio streams
  get a weather stream's id).
It leaves out every station Radio Browser already has (same stream, same call letters in the same state, or the
same name in the same state), tests that every stream answers with audio the app plays (MP3, AAC, Ogg Vorbis;
not Opus or FLAC), and writes core/station_catalog_data.cpp, which the app searches together with Radio Browser
(core/catalog.cpp).

Usage:
  python3 -I tools/build_station_catalog.py --fetch --check   # download the lists again, test the streams
  python3 -I tools/build_station_catalog.py --fetch-internet --check   # only the internet-only lists again
  python3 -I tools/build_station_catalog.py --fetch-weather --check    # only the weather radio lists again
                                                                         # (not WXRadio's: --fetch does that)
  python3 -I tools/build_station_catalog.py --check-added     # test only the stations added by hand (and Ogg
                                                                #   streams tested before Ogg Vorbis played)
  python3 -I tools/build_station_catalog.py --check-new       # also test every stream never tested before
                                                                #   (stations new in the saved lists)
  python3 -I tools/build_station_catalog.py                   # rebuild from what was downloaded and tested
Downloads and test results are kept in build/station-catalog/. A generic User-Agent is sent, nothing else.
"""
import collections
import concurrent.futures
import datetime
import glob
import hashlib
import html
import json
import os
import re
import socket
import ssl
import subprocess
import sys
import threading
import time
import urllib.parse

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CACHE = os.path.join(ROOT, "build", "station-catalog")
SRC = os.path.join(CACHE, "sources")
CHECKS = os.path.join(CACHE, "checks.json")
OUT = os.path.join(ROOT, "core", "station_catalog_data.cpp")
ADDED = os.path.join(ROOT, "tools", "added_stations.json")
UA = "BerryBurstRadio/1.0"

US_STATES = {
    "AL": "Alabama", "AK": "Alaska", "AZ": "Arizona", "AR": "Arkansas", "CA": "California", "CO": "Colorado",
    "CT": "Connecticut", "DE": "Delaware", "FL": "Florida", "GA": "Georgia", "HI": "Hawaii", "ID": "Idaho",
    "IL": "Illinois", "IN": "Indiana", "IA": "Iowa", "KS": "Kansas", "KY": "Kentucky", "LA": "Louisiana",
    "ME": "Maine", "MD": "Maryland", "MA": "Massachusetts", "MI": "Michigan", "MN": "Minnesota",
    "MS": "Mississippi", "MO": "Missouri", "MT": "Montana", "NE": "Nebraska", "NV": "Nevada",
    "NH": "New Hampshire", "NJ": "New Jersey", "NM": "New Mexico", "NY": "New York", "NC": "North Carolina",
    "ND": "North Dakota", "OH": "Ohio", "OK": "Oklahoma", "OR": "Oregon", "PA": "Pennsylvania",
    "RI": "Rhode Island", "SC": "South Carolina", "SD": "South Dakota", "TN": "Tennessee", "TX": "Texas",
    "UT": "Utah", "VT": "Vermont", "VA": "Virginia", "WA": "Washington", "WV": "West Virginia",
    "WI": "Wisconsin", "WY": "Wyoming", "DC": "District of Columbia", "PR": "Puerto Rico",
    "GU": "Guam", "VI": "US Virgin Islands",
}
CA_PROVINCES = {
    "AB": "Alberta", "BC": "British Columbia", "MB": "Manitoba", "NB": "New Brunswick",
    "NL": "Newfoundland and Labrador", "NS": "Nova Scotia", "NT": "Northwest Territories", "NU": "Nunavut",
    "ON": "Ontario", "PE": "Prince Edward Island", "QC": "Quebec", "SK": "Saskatchewan", "YT": "Yukon",
}
AU_STATES = {
    "NSW": "New South Wales", "VIC": "Victoria", "QLD": "Queensland", "WA": "Western Australia",
    "SA": "South Australia", "TAS": "Tasmania", "ACT": "Australian Capital Territory", "NT": "Northern Territory",
}
COUNTRY_NAMES = {"US": "United States", "MX": "Mexico", "CA": "Canada", "AU": "Australia", "NZ": "New Zealand",
                 "PR": "Puerto Rico"}

# iHeart genre -> Radio Browser style tags (lower case, as the app's Genres page lists them)
GENRE_TAGS = {
    "Christian & Gospel": "christian,gospel", "Country": "country", "Oldies": "oldies",
    "Public Radio": "public radio,news", "News & Talk": "news,talk", "Spanish": "spanish",
    "Top 40 & Pop": "pop,top 40", "Sports": "sports", "Rock": "rock", "Classic Rock": "classic rock",
    "Mix": "adult contemporary", "Mix & Variety": "adult contemporary,variety", "Hip Hop and R&B": "hip hop,r&b",
    "R&B": "r&b", "Classical": "classical", "Alternative": "alternative", "Jazz": "jazz",
    "80s & 90s Hits": "80s,90s", "Community Radio": "community radio", "Dance": "dance",
    "World": "world music", "Romantic Ballad": "ballads,latin", "Holiday": "christmas",
    "Regional Mexicano": "regional mexican", "Mexico": "mexican", "Kids & Family": "kids",
    "Reggae & Island": "reggae", "College Radio": "college radio", "Christmas": "christmas",
    "Easy Listening": "easy listening", "International": "world music", "Halloween": "halloween",
    "Blues": "blues", "Decades": "oldies", "Metal": "metal", "Pride": "lgbt",
}
SKIP_GENRES = {"Default", "Hosts and DJs"}  # test and internal feeds
SPANISH_GENRES = {"Spanish", "Regional Mexicano", "Romantic Ballad", "Mexico"}
STREAM_ORDER = ["secure_shoutcast_stream", "shoutcast_stream", "secure_mp3_pls_stream", "secure_hls_stream",
                "hls_stream", "secure_pls_stream", "pls_stream", "pivot_hls_stream"]

# Frequent beginnings of addresses, written as ~0..~9 in the data file to keep it small (core/catalog.cpp
# expands them; keep the two lists the same).
PREFIXES = [
    "https://stream.revma.ihrhls.com/zc",
    "https://playerservices.streamtheworld.com/api/livestream-redirect/",
    "https://i.iheart.com/v3/re/assets/images/",
    "https://live.amperwave.net/direct/",
    "https://maestro.emfcdn.com/stream_for/",
    "https://playerservices.streamtheworld.com/pls/",
    ".securenetsystems.net/",
    "https://stingray.leanstream.co/",
    "https://wxradio.org/",
    "https://www.",
    # ~A.. from here on
    "https://assets.laut.fm/",
    ".stream.laut.fm/",
    "https://laut.fm/",
    "https://api.somafm.com/",
    "https://somafm.com/",
]
PREFIX_CODES = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ"


def log(*a):
    print(*a, flush=True)


# ---------------------------------------------------------------- fetching

def curl_json(url, path):
    r = subprocess.run(["curl", "-s", "-f", "-L", "-A", UA, "--max-time", "120", "-o", path, url])
    if r.returncode != 0:
        raise SystemExit(f"download failed ({r.returncode}): {url}")
    with open(path, encoding="utf-8") as fh:
        return json.load(fh)


def fetch():
    os.makedirs(SRC, exist_ok=True)
    for f in glob.glob(os.path.join(SRC, "*")):
        os.remove(f)
    base = "https://api.iheart.com/api/v2/content/liveStations?limit=1000"
    n = 0
    for sid in range(1, 61):  # US states and territories, one list each (paging the whole list skips stations)
        d = curl_json(f"{base}&stateId={sid}", os.path.join(SRC, f"iheart-us-state{sid}.json"))
        n += len(d.get("hits", []))
    for off in range(0, 11000, 1000):  # the whole list too: national and digital stations
        curl_json(f"{base}&offset={off}", os.path.join(SRC, f"iheart-us-all{off}.json"))
    curl_json(f"{base}&countryCode=MX", os.path.join(SRC, "iheart-mx.json"))
    for host in ("ca", "au", "nz"):
        for off in (0, 1000, 2000):
            curl_json(f"https://{host}.api.iheart.com/api/v2/content/liveStations?limit=1000&offset={off}",
                      os.path.join(SRC, f"iheart-{host}{off}.json"))
    log(f"iHeart lists downloaded ({n} US state entries)")
    r = subprocess.run(["curl", "-s", "-f", "-L", "-A", UA, "--max-time", "60", "-o",
                        os.path.join(SRC, "wxradio-us.html"), "https://wxradio.us/"])
    if r.returncode != 0:
        raise SystemExit("wxradio.us download failed")
    for cc in ("US", "CA", "AU", "NZ", "MX", "PR", "GU", "VI"):
        curl_json(f"https://de1.api.radio-browser.info/json/stations/search?countrycode={cc}&hidebroken=false"
                  f"&limit=100000", os.path.join(SRC, f"radiobrowser-{cc}.json"))
    save_countryless()
    log("Radio Browser lists downloaded (to leave out stations the app already has)")


def save_countryless():
    """Radio Browser stations filed without a country ("WiLD 94.9 (KYLD)"): only the whole list has them. The
    whole list's addresses and names are kept too (rbindex-all.json), to mark internet-only stations it has."""
    whole = os.path.join(CACHE, "radiobrowser-whole.json")
    r = subprocess.run(["curl", "-s", "-f", "-L", "--compressed", "-A", UA, "--max-time", "600", "-o", whole,
                        "https://de1.api.radio-browser.info/json/stations?hidebroken=true&limit=200000"])
    if r.returncode != 0:
        raise SystemExit("Radio Browser download failed")
    with open(whole, encoding="utf-8") as fh:
        everything = json.load(fh)
    none = [s for s in everything if not (s.get("countrycode") or "").strip()]
    os.remove(whole)
    with open(os.path.join(SRC, "radiobrowser-nocountry.json"), "w", encoding="utf-8") as fh:
        json.dump(none, fh)
    index = [[s.get("url") or "", s.get("url_resolved") or "", s.get("name") or ""]
             for s in everything if s.get("lastcheckok")]
    with open(os.path.join(SRC, "rbindex-all.json"), "w", encoding="utf-8") as fh:
        json.dump(index, fh)


def fetch_internet():
    """laut.fm's stations and listeners, SomaFM's channels, the Icecast directory, and Radio Browser's whole list
    (to mark the ones it has)."""
    os.makedirs(SRC, exist_ok=True)
    curl_json("https://api.laut.fm/stations", os.path.join(SRC, "inet-lautfm-stations.json"))
    time.sleep(1)
    curl_json("https://api.laut.fm/listeners", os.path.join(SRC, "inet-lautfm-listeners.json"))
    time.sleep(1)
    curl_json("https://api.somafm.com/channels.json", os.path.join(SRC, "inet-somafm.json"))
    r = subprocess.run(["curl", "-s", "-f", "-L", "-A", UA, "--max-time", "300", "-o",
                        os.path.join(SRC, "inet-icecast-yp.xml"), "https://dir.xiph.org/yp.xml"])
    if r.returncode != 0:
        raise SystemExit("Icecast directory download failed")
    save_countryless()
    log("internet-only lists downloaded (laut.fm, SomaFM, Icecast directory) and Radio Browser's whole list")


def load_hits(pattern):
    out = []
    for f in sorted(glob.glob(os.path.join(SRC, pattern))):
        with open(f, encoding="utf-8") as fh:
            out += json.load(fh).get("hits", [])
    return out


# ---------------------------------------------------------------- stations from the lists

def norm_name(s):
    return re.sub(r"[^0-9a-z]", "", (s or "").lower())


def call_parts(call_letters):
    """'WLLD-FM' -> ('WLLD', 'FM'); 'WRKH-HD2' -> ('WRKH', 'HD2'); '2ONE-HD2' -> ('2ONE', 'HD2')."""
    m = re.match(r"^([A-Z0-9]+)(?:-([A-Z0-9]+))?$", (call_letters or "").upper())
    return (m.group(1), m.group(2) or "") if m else ("", "")


def display_name(h, city):
    name = html.unescape((h.get("name") or "").strip())
    call, band = call_parts(h.get("callLetters"))
    freq = (h.get("freq") or "").strip()
    parts = []
    is_call = bool(re.match(r"^[KWC][A-Z]{2,3}$", call)) or bool(re.match(r"^X[A-Z]{2,4}$", call))
    ident = call if is_call and not re.search(r"\b" + call + r"\b", name.upper()) else ""
    hd = band if re.match(r"^HD\d$", band) else ""
    if band in ("FM", "AM") or hd:
        fb = ""
        if freq and freq not in name:
            fb = freq + (" " + band if band in ("FM", "AM") else "")
        if hd and not re.search(r"\bHD\s?-?" + hd[2] + r"\b", name.upper()):
            fb = (fb + " " + hd).strip()
        ident = (ident + " " + fb).strip()
    if ident:
        parts.append(ident)
    if city and city.lower() not in name.lower():
        parts.append(city)
    label = name
    if parts:
        label += " (" + ", ".join(parts) + ")"
    return label, hd


def canonical_stream(u):
    """K-LOVE and Air1 list one stream per transmitter with only ?id=NNNN added: the same stream."""
    if "maestro.emfcdn.com/" in u:
        return u.split("?", 1)[0]
    return u


def stream_candidates(streams):
    out = []
    for k in STREAM_ORDER:
        u = (streams or {}).get(k)
        if u:
            u = canonical_stream(u)
            if u not in out:
                out.append(u)
    for k, u in sorted((streams or {}).items()):
        if u:
            u = canonical_stream(u)
            if u not in out:
                out.append(u)
    return out


def iheart_stations():
    by_id = {}
    us = load_hits("iheart-us-state*.json") + load_hits("iheart-us-all*.json") + load_hits("iheart-mx.json")
    intl = load_hits("iheart-ca*.json") + load_hits("iheart-au*.json") + load_hits("iheart-nz*.json")
    for h in us + intl:
        cc = (h.get("countries") or "").upper()
        if cc not in ("US", "MX", "CA", "AU", "NZ"):
            continue
        if h.get("isActive") is False:
            continue
        by_id.setdefault(h["id"], h)
    out = []
    for h in by_id.values():
        genres = [g["name"] for g in sorted(h.get("genres") or [], key=lambda g: not g.get("primary"))]
        if any(g in SKIP_GENRES for g in genres) or re.match(r"^\d{3}[A-Z]{3,}$", h.get("name") or ""):
            continue
        if re.search(r"\btest\b", (h.get("name") or ""), re.I):
            continue
        cc = h["countries"].upper()
        markets = h.get("markets") or []
        m = next((x for x in markets if x.get("primary") and not (x.get("stateAbbreviation") or "").startswith("states/")),
                 None) or next((x for x in markets if not (x.get("stateAbbreviation") or "").startswith("states/")), None)
        city = (m or {}).get("city") or ""
        if city.lower() == "national":
            city = ""
        st = ((m or {}).get("stateAbbreviation") or "").upper()
        if cc == "US":
            state = US_STATES.get(st, "")
            if st == "PR":
                cc, state = "PR", ""
        elif cc == "CA":
            state = CA_PROVINCES.get(st, "")
        elif cc == "AU":
            state = AU_STATES.get(st, "")
        else:
            state = ""
        label, hd = display_name(h, city)
        tags = []
        for g in genres:
            for t in GENRE_TAGS.get(g, "").split(","):
                if t and t not in tags:
                    tags.append(t)
        if hd:
            tags.append("hd radio")
        lang = "english"
        if cc == "MX" or any(g in SPANISH_GENRES for g in genres):
            lang = "spanish"
        elif cc == "CA" and (st == "QC" and not re.search(r"CJAD|CHOM|Virgin|The Beat|TSN|CKGM|CFQR|Pulse|CJFM|CKBE",
                                                           h.get("name") or "")
                             or re.search(r"Rouge|Énergie|Energie|Boom|Rythme|CKOI|Radio-Canada", h.get("name") or "")):
            lang = "french"
        call, band = call_parts(h.get("callLetters"))
        freq = (h.get("freq") or "").strip()
        search = " ".join(x for x in [call, (call + "-" + band) if band else "", freq, city, state] if x).lower()
        logo = h.get("logo") or ""
        if logo.startswith("https://i.iheart.com/") and "?" not in logo:
            logo += "?ops=fit(160,160)"
        out.append({
            "id": f"ih{h['id']}",
            "name": label,
            "urls": stream_candidates(h.get("streams")),
            "homepage": h.get("website") or "",
            "favicon": logo,
            "tags": ",".join(tags),
            "cc": cc,
            "state": state,
            "lang": lang,
            "rank": int(h.get("cume") or 0),
            "search": search,
            "call": call,
            "band": band,
            "freq": freq,
            "fcc": str(h.get("fccFacilityId") or ""),
            "source": "iheart",
        })
    return out


def weather_stations(tx=None):
    """WXRadio's streams, from wxradio.us. tx: the NWR transmitter list, for the counties each one covers."""
    tx = tx or {}
    with open(os.path.join(SRC, "wxradio-us.html"), encoding="utf-8", errors="replace") as fh:
        t = fh.read()
    out = []
    seen = set()
    for url, body in re.findall(r'<li\s+data-path="([^"]+)"(.*?)</li>', t, flags=re.S):
        if not url.startswith("http") or "weather.gov/media" in url or "/content/" in url:
            continue  # recordings, announcements and inactive streams
        st = re.search(r'class="pwsited">([^<]*)</span>', body)
        state = html.unescape(st.group(1).strip()) if st else ""
        text = re.sub(r"<[^>]+>", " ", body)
        text = html.unescape(re.sub(r"\s+", " ", text)).strip()
        text = re.sub(r'^.*?data-buy-url="[^"]*">', "", text).strip()
        m = re.match(re.escape(state) + r"\s+(.*?)\s+(16\d\.\d{3})", text)
        if not state or not m:
            continue
        city, freq = m.group(1).strip(), m.group(2)
        call = ""
        cm = re.search(r"-((?:K|W)[A-Z]{2}\d{2,3}|WZ\d{4}|WNG\d{3})(?:-|$)", url.rsplit("/", 1)[-1])
        if cm:
            call = cm.group(1)
        elif tx:  # its address gives no call sign: the one transmitter of that town, if it's on that frequency
            st2 = next((k for k, v in US_STATES.items() if v.lower() == state.lower()), "")
            c = wx_call_by_town(tx, city, st2)
            if c and (tx[c].get("FREQ") or "").strip() == freq:
                call = c
        alt = bool(re.search(r"-alt\d*$|-A$", url)) or "(alt)" in text
        key = (call or city, alt and url)
        if url in seen:
            continue
        seen.add(url)
        name = "NOAA Weather Radio" + (" " + call if call else "") + ", " + city + ", " + freq + " MHz"
        if alt:
            n = re.search(r"-alt(\d*)$", url)
            k = int(n.group(1)) if n and n.group(1) else 1
            name += " (" + {1: "second", 2: "third", 3: "fourth"}.get(k, f"stream {k + 1}") + " stream)"
            name = name.replace("(stream ", "(").replace(" stream stream)", " stream)")
        if "Marine" in url:
            name = name.replace("NOAA Weather Radio", "NOAA Marine Weather Radio")
        out.append({
            "id": wx_id(url),
            "name": name,
            "urls": [url],
            "homepage": "https://wxradio.us/",
            "favicon": "",
            "tags": "weather radio,noaa weather radio,weather",
            "cc": "US",
            "state": state,
            "lang": "english",
            "rank": 0,
            "search": wx_search_words([call, city, state, freq], tx.get(call)),
            "call": call, "band": "WX", "freq": freq, "fcc": "",
            "source": "wxradio",
        })
    return out


# ---------------------------------------------------------------- more weather radio streams

WEATHER_SOURCES = ("wxradio", "wx-gwes", "wx-weatherusa", "wx-other")
WX_NEW_SOURCES = WEATHER_SOURCES[1:]

# NOAA Weather Radio call signs: these prefixes and two digits (KEC61, WXK58), KBS/KPS/KUT/WNG and three digits,
# WZ and four digits (every NWR transmitter has one of these). Only these prefixes, so a station's "/wow64"
# stream doesn't count. Keep in step with offLimits() in core/stream_scanner.cpp.
NWR_CALL_RE = re.compile(
    r"(?<![A-Za-z0-9])((?:KAD|KAE|KBA|KDO|KDX|KEB|KEC|KGG|KHA|KHB|KHC|KID|KIG|KIH|KJY|KQC|KSC|KWL|KWN|KWO|KXI"
    r"|KZZ|WSM|WWF|WWG|WWH|WWQ|WXJ|WXK|WXL|WXM|WXN)\d{2}|(?:KBS|KPS|KUT|WNG)\d{3}|WZ\d{4})(?![A-Za-z0-9])", re.I)
WEATHER_HOST_WORDS = ("wxradio", "gwes-cdn", "weatherusa", "weatherradio")


def is_weather_url(u):
    """A weather radio stream, by its address (its server, an /NWR/ folder or an NWR call sign as its name): kept
    off the internet-only lists."""
    p = urllib.parse.urlsplit(u or "")
    host = (p.hostname or "").lower()
    if any(w in host for w in WEATHER_HOST_WORDS):
        return True
    path = urllib.parse.unquote(p.path or "")
    return "/nwr/" in path.lower() or bool(NWR_CALL_RE.search(path))


# Volunteers' Icecast servers that carry weather radio: their public status page lists every stream on them.
WX_ICECAST_SERVERS = [
    "https://wxr.bemidjiwx.org", "https://icecast.wxstream.org", "https://noaaradio.herseyweather.com",
    "http://streams.prosaic-expressions.com:8000", "http://web.rollernet.us:8000",
    "https://broadcast.bismarckweather.net",
]
# One server under two names.
WX_DOMAIN_ALIAS = {"herseynoaaradio.freeddns.org": "herseyweather.com"}
# Who runs a server, as listeners know them, and their page.
WX_PROVIDERS = {
    "gwes-cdn.net": ("GWES", "https://weatherradio.org/"),
    "weatherusa.net": ("weatherUSA", "https://www.weatherusa.net/radio"),
    "bemidjiwx.org": ("Bemidji Weather", "https://bemidjiwx.org/"),
    "wxstream.org": ("WXStream", "https://icecast.wxstream.org/"),
    "herseyweather.com": ("Hersey Weather", "https://www.herseyweather.com/"),
    "prosaic-expressions.com": ("Prosaic Expressions", "http://streams.prosaic-expressions.com:8000/"),
    "rollernet.us": ("Roller Network", "http://www.rollernet.us/wxradio.html"),
    "bismarckweather.net": ("Bismarck Weather", "https://bismarckweather.net/"),
    "mikev.com": ("MikeV", "https://mikev.com/home/noaa-weather-radio-feed-khb36/"),
    "from-va.com": ("Clifton Virginia Weather", "https://cliftonvaweather.com/"),
    "bobc.io": ("bobc.io", "https://wxradio.bobc.io/"),
    "mymishawakaweather.com": ("My Mishawaka Weather", "https://www.mymishawakaweather.com/"),
    "zeno.fm": ("Zeno.FM", "https://zeno.fm/"),
    "fastcast4u.com": ("Memphis Weather Radio", "https://memphisweatherradio.com/"),
}
WX_PRIORITY = {"wxradio": 0, "wx-gwes": 1, "wx-weatherusa": 2, "wx-other": 3}


def fetch_weather():
    """The weather radio lists besides WXRadio's (see the top of this file), and GWES's NWR transmitter list."""
    os.makedirs(SRC, exist_ok=True)
    for f in glob.glob(os.path.join(SRC, "wx-*")):
        os.remove(f)
    curl_json("https://icestats.weatherradio.org/", os.path.join(SRC, "wx-gwes.json"))
    curl_json("https://transmitters.weatherradio.org/", os.path.join(SRC, "wx-transmitters.json"))
    curl_json("https://api.weatherusa.net/v1/wxradio", os.path.join(SRC, "wx-weatherusa.json"))
    for base in WX_ICECAST_SERVERS:
        host = urllib.parse.urlsplit(base).hostname
        path = os.path.join(SRC, f"wx-ice-{host}.json")
        r = subprocess.run(["curl", "-s", "-f", "-L", "-A", UA, "--max-time", "30", "-o", path,
                            base + "/status-json.xsl"])
        if r.returncode != 0:
            log(f"  {host} didn't answer: its streams are left out this time")
            if os.path.exists(path):
                os.remove(path)
    r = subprocess.run(["curl", "-s", "-f", "-L", "-A", UA, "--max-time", "60", "-o",
                        os.path.join(SRC, "wx-broadcast-weather.html"),
                        "https://broadcast-weather.net/live_noaa_weather_n.html"])
    if r.returncode != 0:
        log("  broadcast-weather.net didn't answer: its list is left out this time")
    log("weather radio lists downloaded (GWES WeatherRadio, weatherUSA, volunteers' servers, broadcast-weather.net)")


def wx_transmitters():
    """NWR transmitters by call sign: town, state, frequency, counties, status."""
    path = os.path.join(SRC, "wx-transmitters.json")
    if not os.path.exists(path):
        return {}
    with open(path, encoding="utf-8") as fh:
        return json.load(fh).get("transmitters", {})


def wx_search_words(words, t):
    """Words to search a weather stream by: call sign, town, state, frequency, and the counties it covers."""
    out = []
    extra = []
    if t:
        extra = [t.get("SITELOC") or ""] + list(t.get("COUNTY") or [])
    for w in list(words) + extra + ["noaa weather radio wx"]:
        w = (w or "").strip().lower()
        if w and w not in out:
            out.append(w)
    return " ".join(out)[:600]


def wx_domain(host):
    host = (host or "").lower()
    host = WX_DOMAIN_ALIAS.get(host, host)
    parts = host.split(".")
    return ".".join(parts[-2:]) if len(parts) >= 2 else host


def wx_stream_key(u):
    """One stream, whatever address it is reached at (http or https, a port or not, a server's other name)."""
    p = urllib.parse.urlsplit(u)
    return wx_domain(p.hostname) + urllib.parse.unquote(p.path or "").rstrip("/").lower()


def wx_new_id(url):
    """A weather stream's id from another server than WXRadio's: wx-gwescdn-KDO89Alt2."""
    p = urllib.parse.urlsplit(url)
    dom = re.sub(r"[^A-Za-z0-9]", "", wx_domain(p.hostname).split(".")[0])[:16]
    tail = re.sub(r"[^A-Za-z0-9]", "", urllib.parse.unquote(p.path or ""))[-40:]
    return f"wx-{dom}-{tail}"


def wx_find_call(*texts):
    for t in texts:
        m = NWR_CALL_RE.search(t or "")
        if m:
            return m.group(1).upper()
    return ""


def wx_call_by_town(tx, town, st2):
    """The one transmitter named after a town in a state ("South Bend", "IN"), or ""."""
    town = (town or "").strip().lower()
    hits = [c for c, t in tx.items() if (t.get("SITENAME") or "").strip().lower() == town and
            (t.get("SITESTATE") or "").upper() == (st2 or "").upper()]
    return hits[0] if len(hits) == 1 else ""


def wx_entry(urls, call, source, provider, homepage, tx, hint):
    """A weather stream's station entry, named from the NWR transmitter list (or what its list says)."""
    t = tx.get(call)
    if t:
        town, st2, freq = t.get("SITENAME") or hint.get("city", ""), t.get("SITESTATE") or t.get("ST") or "", \
            t.get("FREQ") or hint.get("freq", "")
        kinds = town.lower()
    else:
        town, st2, freq = hint.get("city", ""), hint.get("state", ""), hint.get("freq", "")
        kinds = (town + " " + hint.get("text", "")).lower()
    marine, spanish = "marine" in kinds, "spanish" in kinds
    town = re.sub(r"\s+(Marine|Spanish)\b", "", town, flags=re.I).strip()
    try:
        freq = f"{float(freq):.3f}" if freq else ""
    except ValueError:
        freq = ""
    st2 = (st2 or "").upper()
    if st2 in ("PR", "VI", "GU", "AS", "MP"):
        cc, state = st2, ""
    else:
        cc, state = "US", US_STATES.get(st2, "")
    if not town or not cc:
        return None
    name = ("NOAA Marine Weather Radio " if marine else "NOAA Weather Radio ") + call + ", " + town
    if freq:
        name += ", " + freq + " MHz"
    if spanish:
        name += " (Spanish)"
    words = [call, town, state or COUNTRY_NAMES.get(cc, cc), freq, provider]
    return {
        "id": wx_new_id(urls[0]),
        "name": name,
        "urls": urls[:3],
        "homepage": homepage,
        "favicon": "",
        "tags": "weather radio,noaa weather radio,weather",
        "cc": cc,
        "state": state,
        "lang": "spanish" if spanish else "english",
        "rank": 0,
        "search": wx_search_words(words, t),
        "call": call, "band": "WX", "freq": freq, "fcc": "",
        "source": source,
        "wx_provider": provider,
    }


def wx_provider_for(host, listed_name=""):
    dom = wx_domain(host)
    if dom in WX_PROVIDERS:
        return WX_PROVIDERS[dom]
    name = (listed_name or "").strip()
    if not name or name.lower() in ("station website", "zeno", "none"):
        name = dom
    return name, f"https://{host}/"


def more_weather_stations(tx, wxradio_urls):
    """Weather radio streams from GWES WeatherRadio, weatherUSA, volunteers' servers, the Icecast directory and
    broadcast-weather.net: one entry per stream (a stream reached at several addresses is one entry, its
    addresses tried in order), leaving out WXRadio's (wxradio_urls) and transmitters that are out of service."""
    found = collections.OrderedDict()  # stream key -> entry
    https_hosts = collections.defaultdict(list)  # domain -> its servers' https names, seen in the lists
    relayed = set()  # volunteers' streams weatherUSA relays: reached through the relay

    def note_https(u):
        p = urllib.parse.urlsplit(u)
        if p.scheme == "https" and p.hostname and p.hostname not in https_hosts[wx_domain(p.hostname)]:
            https_hosts[wx_domain(p.hostname)].append(p.hostname)

    def add(urls, call, source, provider, homepage, hint):
        urls = [u for u in urls if u]
        if not urls or not call:
            return
        key = wx_stream_key(urls[0])
        if key in wxradio_urls or key in relayed or any("wxradio" in (urllib.parse.urlsplit(u).hostname or "")
                                                         for u in urls):
            return  # WXRadio's streams come from its own list (its terms: no harvesting)
        t = tx.get(call)
        if t and (t.get("STATUS") or "").upper() == "OUT OF SERVICE":
            return  # the transmitter is off the air: its stream would be static
        if key in found:
            for u in urls:
                if u not in found[key]["urls"]:
                    found[key]["urls"].append(u)
            return
        e = wx_entry(urls, call, source, provider, homepage, tx, hint)
        if e:
            found[key] = e

    def load(name):
        path = os.path.join(SRC, name)
        if not os.path.exists(path):
            return None
        with open(path, encoding="utf-8", errors="replace") as fh:
            return json.load(fh) if name.endswith(".json") else fh.read()

    # weatherUSA's list first, for its relays and the https names of volunteers' servers
    wu = (load("wx-weatherusa.json") or {}).get("sources", [])
    for s in wu:
        for u in (s.get("listen_url"), s.get("external_stream")):
            if u:
                note_https(u)
        if s.get("source") == "relay" and s.get("external_stream"):
            relayed.add(wx_stream_key(s["external_stream"]))

    def town_state(loc):
        m = re.match(r"^\s*(.*?),\s*([A-Z]{2})\s*$", loc or "")
        return (m.group(1), m.group(2)) if m else (loc or "", "")

    # GWES WeatherRadio
    g = (load("wx-gwes.json") or {}).get("icestats", {}).get("source", [])
    for s in [g] if isinstance(g, dict) else g:
        url = s.get("listenurl") or ""
        if "ogg" in (s.get("server_type") or "").lower() and (s.get("subtype") or "vorbis").lower() != "vorbis":
            continue  # Opus or FLAC in Ogg: the app plays MP3, AAC and Ogg Vorbis
        sn = s.get("server_name") or ""
        call = wx_find_call(sn, urllib.parse.urlsplit(url).path)
        m = re.match(r"^(.*?),\s*([A-Z]{2})\s*-", sn)
        hint = {"city": m.group(1) if m else "", "state": m.group(2) if m else "",
                "text": sn + " " + (s.get("server_description") or "")}
        add([url], call, "wx-gwes", "GWES", "https://weatherradio.org/", hint)

    # weatherUSA: its own streams and relays, and the volunteers' streams it links to
    for s in wu:
        url = s.get("listen_url") or ""
        call = (s.get("callsign") or "").upper()
        if not NWR_CALL_RE.fullmatch(call):
            call = wx_find_call(s.get("callsign"), s.get("station_id"), urllib.parse.urlsplit(url).path)
        town, st2 = town_state(s.get("location"))
        hint = {"city": town, "state": st2, "freq": s.get("freq") or "", "text": s.get("location") or ""}
        host = urllib.parse.urlsplit(url).hostname or ""
        if wx_domain(host) == "weatherusa.net":
            add([url], call, "wx-weatherusa", "weatherUSA", "https://www.weatherusa.net/radio", hint)
        else:
            prov, home = wx_provider_for(host, s.get("website_name"))
            add([url], call, "wx-other", prov, s.get("website_url") or home, hint)

    # volunteers' own servers: every weather stream on them
    for path in sorted(glob.glob(os.path.join(SRC, "wx-ice-*.json"))):
        try:
            with open(path, encoding="utf-8", errors="replace") as fh:
                src = json.load(fh).get("icestats", {}).get("source", [])
        except ValueError:
            continue
        for s in [src] if isinstance(src, dict) else src:
            url = s.get("listenurl") or ""
            kind = (s.get("server_type") or "").lower()
            text = f"{s.get('server_name') or ''} {s.get('server_description') or ''}"
            p = urllib.parse.urlsplit(url)
            if "ogg" in kind and (s.get("subtype") or "vorbis").lower() != "vorbis":
                continue  # Opus or FLAC in Ogg: the app plays MP3, AAC and Ogg Vorbis
            if not url or re.search(r"pihole|\btest|backup|private", url + " " + text, re.I):
                continue
            call = wx_find_call(p.path, text)
            if not call:
                continue
            port_https = p.port == 443 and p.scheme == "http"
            urls = [f"https://{h}{p.path}" for h in https_hosts.get(wx_domain(p.hostname), [])]
            if port_https:
                urls.append(f"https://{p.hostname}{p.path}")
            else:
                urls.append(url)
            prov, home = wx_provider_for(p.hostname)
            add(urls, call, "wx-other", prov, home, {"text": text})

    # the Icecast directory
    yp = os.path.join(SRC, "inet-icecast-yp.xml")
    if os.path.exists(yp):
        import xml.etree.ElementTree as ET
        for e in ET.parse(yp).getroot().findall("entry"):
            url = (e.findtext("listen_url") or "").strip()
            name = html.unescape(e.findtext("server_name") or "")
            genre = html.unescape(e.findtext("genre") or "")
            kind = (e.findtext("server_type") or "").lower()
            if not url.startswith(("http://", "https://")) or not any(k in kind for k in ("mpeg", "mp3", "aac")):
                continue
            if not (is_weather_url(url) or re.search(r"noaa|weather radio|\bnwr\b", name + " " + genre, re.I)):
                continue
            p = urllib.parse.urlsplit(url)
            call = wx_find_call(p.path, name)
            if not call:
                continue
            urls = [f"https://{h}{p.path}" for h in https_hosts.get(wx_domain(p.hostname), [])] + [url]
            if wx_domain(p.hostname) == "weatherusa.net":
                add(urls, call, "wx-weatherusa", "weatherUSA", "https://www.weatherusa.net/radio", {"text": name})
            else:
                prov, home = wx_provider_for(p.hostname)
                add(urls, call, "wx-other", prov, home, {"text": name})

    # broadcast-weather.net's list
    bw = load("wx-broadcast-weather.html") or ""
    for url, label in re.findall(r"url\(['\"]([^'\"]+)['\"]\)[^>]*>([^<]*)", bw):
        if "weather.gov/media" in url:
            continue  # recordings
        m = re.match(r"^\s*(?:Live\s+)?(.*?),\s*([A-Z]{2})\s*$", html.unescape(label))
        town, st2 = (m.group(1), m.group(2)) if m else ("", "")
        p = urllib.parse.urlsplit(url)
        call = wx_find_call(p.path) or wx_call_by_town(tx, town, st2)
        host = p.hostname or ""
        if wx_domain(host) == "weatherusa.net":
            add([url], call, "wx-weatherusa", "weatherUSA", "https://www.weatherusa.net/radio",
                {"city": town, "state": st2})
        else:
            prov, home = wx_provider_for(host)
            add([url], call, "wx-other", prov, home, {"city": town, "state": st2})

    out = list(found.values())
    for e in out:
        e["urls"] = e["urls"][:3]
    return out


# ---------------------------------------------------------------- stations added by hand

def added_stations(tx, wx):
    """tools/added_stations.json: (stations, weather streams), as the other lists' entries, marked "added". A
    weather stream another weather list already has (in wx) isn't made again: that entry is marked "added"."""
    if not os.path.exists(ADDED):
        return [], []
    with open(ADDED, encoding="utf-8") as fh:
        doc = json.load(fh)
    out, new_wx = [], []
    listed = collections.defaultdict(list)
    for st in wx:
        for u in st["urls"]:
            listed[wx_stream_key(u)].append(st)
    for s in doc.get("stations", []):
        slug = re.sub(r"[^a-z0-9]+", "-", s["name"].lower().replace("&", " and ")).strip("-")[:48]
        out.append({
            "id": "add-" + slug,
            "name": s["name"],
            "urls": [s["url"]],
            "homepage": s.get("homepage", ""),
            "favicon": "",
            "tags": s.get("tags", ""),
            "cc": s.get("cc", "US"),
            "state": s.get("state", ""),
            "lang": s.get("lang", "english"),
            "rank": 0,
            "search": (s.get("search") or "")[:600],
            "call": s.get("call", ""), "band": s.get("band", ""), "freq": s.get("freq", ""), "fcc": "",
            "source": "added",
            "added": True,
            "codec_guess": s.get("codec", ""),
        })
    for w in doc.get("weather", []):
        url, call = w["url"], w["call"].upper()
        if listed.get(wx_stream_key(url)):
            for st in listed[wx_stream_key(url)]:  # on a weather list now: kept like the ones added here
                st["added"] = True
                st.setdefault("codec_guess", w.get("codec", ""))
            continue
        st2 = next((k for k, v in US_STATES.items() if v.lower() == w["state"].lower()), w["state"].upper())
        cc, state = ("US", US_STATES.get(st2, "")) if st2 not in ("PR", "VI", "GU") else (st2, "")
        t = tx.get(call) or {}
        try:
            freq = f"{float(w.get('freq') or t.get('FREQ') or ''):.3f}"
        except ValueError:
            freq = ""
        host = (urllib.parse.urlsplit(url).hostname or "").lower()
        if host.endswith("wxradio.org"):
            source, prov, home, wid = "wxradio", "WXRadio", "https://wxradio.us/", wx_id(url)
        else:
            source = "wx-gwes" if wx_domain(host) == "gwes-cdn.net" else "wx-other"
            prov, home = wx_provider_for(host)
            wid = wx_new_id(url)
        name = "NOAA Weather Radio " + call + ", " + w["town"] + (", " + freq + " MHz" if freq else "")
        words = [call, w["town"], state or COUNTRY_NAMES.get(cc, cc), freq, prov] + (w.get("search") or "").split()
        new_wx.append({
            "id": wid,
            "name": name,
            "urls": [url],
            "homepage": home,
            "favicon": "",
            "tags": "weather radio,noaa weather radio,weather",
            "cc": cc,
            "state": state,
            "lang": "english",
            "rank": 0,
            "search": wx_search_words(words, tx.get(call)),
            "call": call, "band": "WX", "freq": freq, "fcc": "",
            "source": source,
            "wx_provider": prov,
            "added": True,
            "codec_guess": w.get("codec", ""),
        })
    return out, new_wx


def url_keys_port(u):
    """url_keys, but one server's streams on different ports stay apart (c17.radioboss.fm:8641 isn't :8000)."""
    keys = url_keys(u)
    p = urllib.parse.urlsplit((u or "").strip())
    if p.port and p.port not in (80, 443):
        host, path = (p.hostname or "").lower(), p.path.rstrip("/;").lower()
        keys.discard(host + path)
        keys.add(f"{host}:{p.port}{path}")
    return keys


def added_duplicates(added, others, idx):
    """The stations added by hand that Radio Browser (its working stations) or the other lists (others) already
    have: the same stream, or the same call letters in the same state. {id: why}"""
    known = set()
    for f in glob.glob(os.path.join(SRC, "radiobrowser-*.json")):
        with open(f, encoding="utf-8") as fh:
            for s in json.load(fh):
                if s.get("lastcheckok"):
                    for u in (s.get("url"), s.get("url_resolved")):
                        known |= url_keys_port(u)
    for st in others:
        for u in st["urls"]:
            known |= url_keys_port(u)
    out = {}
    for st in added:
        if any(url_keys_port(u) & known for u in st["urls"]):
            out[st["id"]] = "the same stream is listed"
        elif st["call"] and (st["cc"], st["call"], "", st["state"].lower()) in idx[1]:
            out[st["id"]] = "the same call letters are listed in " + st["state"]
    return out


# ---------------------------------------------------------------- internet-only stations

INTERNET_SOURCES = ("lautfm", "somafm", "icecast")

# Genre words as laut.fm's users and Icecast servers write them -> the app's genre tags ("" leaves one out).
TAG_FIX = {
    "80er": "80s", "90er": "90s", "70er": "70s", "60er": "60s", "50er": "50s", "00er": "2000s", "10er": "2010s",
    "20er": "2020s", "00s": "2000s", "10s": "2010s", "20s": "2020s", "dance & electronic": "dance,electronic",
    "hip-hop": "hip hop", "hiphop": "hip hop", "deutsch": "german", "deutsch-rap": "german rap",
    "deutschrap": "german rap", "deutscher hip-hop": "german hip hop", "deutsch-pop": "german pop",
    "deutsch-rock": "german rock", "deutsche schlager": "schlager", "pop-schlager": "schlager",
    "schlager-oldies": "schlager,oldies", "klassik": "classical", "classic": "classical", "volksmusik": "folk",
    "weihnachtslieder": "christmas", "weihnachten": "christmas", "x-mas": "christmas", "xmas": "christmas",
    "kinderlieder": "kids", "kinder": "kids", "mittelalter": "medieval", "lovesongs": "love songs",
    "pop-rock": "pop rock", "indie-rock": "indie rock", "indie-pop": "indie pop", "synth-pop": "synthpop",
    "rock'n'roll": "rock n roll", "rock & roll": "rock n roll", "lo-fi": "lofi", "querbeet": "variety",
    "mix": "variety", "mixed": "variety", "varied": "variety", "various": "variety", "top40": "top 40",
    "chr": "top 40", "ac": "adult contemporary", "hot ac": "adult contemporary", "religous": "religious",
    "otr": "old time radio", "world": "world music", "hörspiel": "audio drama", "radio drama": "audio drama",
    "r'n'b": "r&b", "rnb": "r&b", "drum & bass": "drum and bass", "dnb": "drum and bass", "italo-disco": "italo disco",
    "dance-pop": "dance pop", "singer-songwriter": "singer songwriter", "post-punk": "post punk",
    "classicrock": "classic rock", "smoothjazz": "smooth jazz", "aktuell": "", "radio": "", "music": "", "all": "",
    "neu": "", "newcomer": "", "best of": "", "live": "", "liveshows": "", "dj": "", "beat": "", "english": "",
    "mainstream": "", "other": "", "assorted": "", "null": "", "unspecified": "", "misc": "", "genre": "",
    "n a": "", "n/a": "", "audio": "", "local": "", "stream": "", "webradio": "", "internet radio": "",
    "online radio": "", "remix": "", "mashup": "", "hits": "hits", "party-hits": "party", "ballermann": "party",
    "mallorca": "party", "karneval": "carnival", "x mas": "christmas",
}
# Genre tags taken from the Icecast directory's free text (anything else there is left out).
ICECAST_TAGS = {
    "pop", "rock", "jazz", "classical", "country", "dance", "electronic", "house", "techno", "trance", "hip hop",
    "rap", "metal", "oldies", "80s", "90s", "70s", "60s", "50s", "2000s", "2010s", "blues", "soul", "funk",
    "reggae", "latin", "ambient", "chillout", "chill", "lounge", "news", "talk", "sports", "christian", "gospel",
    "folk", "alternative", "indie", "punk", "top 40", "hits", "schlager", "disco", "r&b", "world music", "kids",
    "comedy", "classic rock", "smooth jazz", "easy listening", "adult contemporary", "religious", "islamic",
    "greek", "instrumental", "soundtrack", "old time radio", "audio drama", "edm", "dubstep", "drum and bass",
    "hardstyle", "hardcore", "trap", "new wave", "gothic", "industrial", "christmas", "celtic", "bluegrass",
    "americana", "reggaeton", "salsa", "tropical", "cumbia", "bachata", "merengue", "k-pop", "j-pop", "anime",
    "lofi", "classic hits", "inspirational", "variety", "eclectic", "experimental", "progressive rock", "hard rock",
    "heavy metal", "psychedelic", "ska", "swing", "big band", "opera", "piano", "acoustic", "electronica",
    "synthpop", "eurodance", "italo disco", "downtempo", "trip hop", "breakbeat", "deep house", "tech house",
    "progressive house", "psytrance", "rockabilly", "rock n roll", "grunge", "emo", "post punk", "britpop",
    "love songs", "medieval", "gaming", "ost", "bollywood", "afrobeats", "afro", "zouk", "kompa", "soca",
    "dancehall", "polka", "chanson", "flamenco", "tango", "fado", "rebetiko", "laiko", "gurbani", "kirtan",
    "quran", "worship", "praise", "contemporary christian", "rnb", "urban", "vaporwave", "synthwave", "chiptune",
}
# Words that mark a broadcast station, a scanner or radio-service feed, or a test stream: none of those is an
# internet-only station.
NOT_INTERNET_RE = re.compile(
    # call letters and band words count only in capitals ("KISS" is a call sign, "Kiss" a word)
    r"(?-i:(?<![A-Za-z0-9])(?:[KW][A-Z]{3}|C[FHIJK][A-Z]{2}|X[EH][A-Z]{2,3})(?:-?(?:FM|AM|LP|HD\d?))?(?![A-Za-z0-9]))"
    r"|(?-i:\b(?:AM|MW|DAB\+?|UKW)\b)|\bfm\b|\bmhz\b|\b\d{2,3}[.,]\d{1,2}\b"
    r"|scanner|police|polic[ií]a|sheriff|\bfire\b|\bems\b|dispatch|public safety|\batc\b|air traffic|aviation"
    r"|artcc|tower|railroad|\brail\b|railway|\bham\b|amateur radio|repeater|skywarn|weather radio|\bnoaa\b"
    r"|\bwx\b|marine|\btest\b|testing|\bdemo\b|encoder|default stream|unspecified name|my station name"
    r"|this is my server name|no name|server name|mb studio|mb recaster|radioboss stream|radiocaster stream"
    r"|instreamer|opticodec|autodj|auto dj|^stream$|^live$|^radio$|^online radio$|^web ?radio$|^icecast",
    re.I)
PLACE_COUNTRY = {
    "deutschland": "DE", "germany": "DE", "österreich": "AT", "austria": "AT", "schweiz": "CH",
    "switzerland": "CH", "suisse": "CH", "nederland": "NL", "niederlande": "NL", "netherlands": "NL",
    "holland": "NL", "belgien": "BE", "belgium": "BE", "belgique": "BE", "luxemburg": "LU", "luxembourg": "LU",
    "brazil": "BR", "brasil": "BR", "brasilien": "BR", "usa": "US", "united states": "US", "uk": "GB",
    "united kingdom": "GB", "england": "GB", "great britain": "GB", "france": "FR", "frankreich": "FR",
    "italien": "IT", "italy": "IT", "italia": "IT", "spanien": "ES", "spain": "ES", "españa": "ES",
    "polen": "PL", "poland": "PL", "polska": "PL", "dänemark": "DK", "denmark": "DK", "schweden": "SE",
    "sweden": "SE", "norwegen": "NO", "norway": "NO", "türkei": "TR", "turkey": "TR", "griechenland": "GR",
    "greece": "GR", "kanada": "CA", "canada": "CA", "australien": "AU", "australia": "AU", "portugal": "PT",
    "tschechien": "CZ", "czech republic": "CZ", "ungarn": "HU", "hungary": "HU", "kroatien": "HR",
    "croatia": "HR", "rumänien": "RO", "romania": "RO", "mexico": "MX", "mexiko": "MX", "méxico": "MX",
    "argentina": "AR", "argentinien": "AR", "südtirol": "IT", "liechtenstein": "LI", "irland": "IE",
    "ireland": "IE", "finnland": "FI", "finland": "FI", "slowenien": "SI", "slovenia": "SI", "serbien": "RS",
    "serbia": "RS", "bulgarien": "BG", "bulgaria": "BG", "slowakei": "SK", "slovakia": "SK", "chile": "CL",
    "kolumbien": "CO", "colombia": "CO", "peru": "PE", "philippines": "PH", "thailand": "TH",
}
# laut.fm's users often name only a city or a German state: the biggest ones, with their country.
PLACE_TOWNS = {
    "DE": "berlin hamburg münchen munich köln cologne frankfurt stuttgart düsseldorf dortmund essen leipzig bremen "
          "dresden hannover nürnberg duisburg bochum wuppertal bielefeld bonn münster karlsruhe mannheim augsburg "
          "wiesbaden gelsenkirchen mönchengladbach braunschweig kiel chemnitz aachen halle magdeburg freiburg "
          "krefeld lübeck oberhausen erfurt mainz rostock kassel hagen saarbrücken potsdam oldenburg osnabrück "
          "heidelberg darmstadt regensburg würzburg ingolstadt ulm wolfsburg göttingen konstanz koblenz trier "
          "jena siegen paderborn bayreuth bamberg passau flensburg schwerin zwickau cottbus nrw "
          "nordrhein-westfalen bayern bavaria niedersachsen hessen sachsen baden-württemberg rheinland-pfalz "
          "thüringen brandenburg schleswig-holstein mecklenburg-vorpommern sachsen-anhalt saarland ruhrgebiet "
          "ruhrpott sauerland allgäu eifel rheinland franken schwarzwald harz ostfriesland emsland münsterland "
          "westfalen pfalz bodensee erzgebirge vogtland oberpfalz grafenwöhr",
    "AT": "wien vienna graz linz salzburg innsbruck klagenfurt villach wels dornbirn steiermark kärnten tirol "
          "vorarlberg oberösterreich niederösterreich burgenland",
    "CH": "zürich zurich genf geneva basel bern lausanne luzern winterthur lugano",
}
TOWN_COUNTRY = {t: cc for cc, towns in PLACE_TOWNS.items() for t in towns.split()}


def genre_tags(words, whitelist=None):
    tags = []
    for w in words:
        w = re.sub(r"\s+", " ", (w or "").strip().lower())
        if not w:
            continue
        fixed = TAG_FIX.get(w, w)
        parts = [x.strip() for x in fixed.split(",")]
        if whitelist is not None and not all(x in whitelist or not x for x in parts):
            # free text: keep the words (and word pairs) that are genres
            ws = re.split(r"[\s_-]+", w)
            parts = []
            for i in range(len(ws)):
                for cand in ((ws[i] + " " + ws[i + 1]) if i + 1 < len(ws) else None, ws[i]):
                    if not cand:
                        continue
                    c = TAG_FIX.get(cand, cand)
                    if c in whitelist and c not in parts:
                        parts.append(c)
        for t in parts:
            if t and (whitelist is None or t in whitelist) and t not in tags and len(t) <= 30:
                tags.append(t)
    return tags[:6]


def place_country(location):
    """The country a laut.fm station names in its location, "" when it names none the tool knows."""
    for part in re.split(r"[,/;|()]+|\s+-\s+|\s+und\s+|\s+&\s+", (location or "").lower()):
        part = part.strip(" .")
        if not part or "@" in part:
            continue
        if part in PLACE_COUNTRY:
            return PLACE_COUNTRY[part]
        if part in TOWN_COUNTRY:
            return TOWN_COUNTRY[part]
        first = part.split(" ")[0]
        if first in TOWN_COUNTRY and len(part.split(" ")) <= 3:
            return TOWN_COUNTRY[first]
    return ""


def clean_place(location):
    """The location without e-mail addresses, web addresses or studio notes."""
    keep = []
    for part in re.split(r"\s+-\s+|[,;|]+", location or ""):
        part = part.strip()
        if not part or "@" in part or "http" in part.lower() or "www." in part.lower() or "mail" in part.lower():
            continue
        if len(part) > 40:
            continue
        keep.append(part)
    return ", ".join(keep)[:60]


def name_key(name):
    """The key the app's scanner finds an Icecast stream by: FNV-1a (64-bit) over the name's letters and digits,
    ASCII letters lower-cased, other UTF-8 bytes kept (core/stream_scanner.cpp computes the same)."""
    h = 0xcbf29ce484222325
    n = 0
    for b in (name or "").encode("utf-8"):
        if 0x41 <= b <= 0x5A:
            b += 0x20
        if (0x30 <= b <= 0x39) or (0x61 <= b <= 0x7A) or b >= 0x80:
            h ^= b
            h = (h * 0x100000001b3) & 0xFFFFFFFFFFFFFFFF
            n += 1
    return ("%016x" % h)[:12] if n else ""


def lautfm_stations():
    path = os.path.join(SRC, "inet-lautfm-stations.json")
    if not os.path.exists(path):
        return []
    with open(path, encoding="utf-8") as fh:
        everything = json.load(fh)
    listeners = {}
    lp = os.path.join(SRC, "inet-lautfm-listeners.json")
    if os.path.exists(lp):
        with open(lp, encoding="utf-8") as fh:
            listeners = json.load(fh)
    out = []
    for s in everything:
        name = (s.get("name") or "").strip()
        url = (s.get("stream_url") or "").strip()
        if not name or not url or s.get("active") is False or not re.match(r"^[a-z0-9_-]+$", name):
            continue
        if listeners and int(listeners.get(name) or 0) < 1:
            continue  # listed once someone listens to it (the app's scanner adds it then)
        title = re.sub(r"\s+", " ", html.unescape(s.get("display_name") or name)).strip()
        if not title or NOT_INTERNET_RE.search(title) and re.search(r"scanner|police|polizei|feuerwehr", title, re.I):
            continue
        label = title if "laut" in title.lower() else title + " (laut.fm)"
        place = clean_place(s.get("location") or "")
        cc = place_country(s.get("location") or "")
        tags = genre_tags(s.get("genres") or [])
        img = (s.get("images") or {}).get("station_120x120") or ""
        words = [name.replace("-", " ").replace("_", " "), place.lower(), "laut.fm lautfm internet radio"]
        out.append({
            "id": "lautfm-" + name,
            "name": label,
            "urls": [url],
            "homepage": s.get("page_url") or ("https://laut.fm/" + name),
            "favicon": img,
            "tags": ",".join(tags),
            "cc": cc,
            "state": "",
            "lang": "",
            "rank": int(listeners.get(name) or 0),
            "search": " ".join(w for w in words if w).lower()[:300],
            "call": "", "band": "", "freq": "", "fcc": "",
            "source": "lautfm",
        })
    return out


def somafm_stations():
    path = os.path.join(SRC, "inet-somafm.json")
    if not os.path.exists(path):
        return []
    with open(path, encoding="utf-8") as fh:
        channels = json.load(fh).get("channels") or []
    out = []
    for c in channels:
        cid = (c.get("id") or "").strip()
        if not re.match(r"^[a-z0-9_-]+$", cid):
            continue
        lists = c.get("playlists") or []
        # SomaFM asks players to use its playlists, which spread listeners over its servers: the best MP3 one
        # first, then the best AAC one.
        order = sorted(lists, key=lambda p: (p.get("format") != "mp3", p.get("quality") != "highest",
                                             p.get("format") != "aac"))
        urls = [p["url"] for p in order if p.get("url")][:3]
        if not urls:
            continue
        title = html.unescape(c.get("title") or cid).strip()
        out.append({
            "id": "somafm-" + cid,
            "name": title + " (SomaFM)",
            "urls": urls,
            "homepage": "https://somafm.com/" + cid + "/",
            "favicon": c.get("image") or "",
            "tags": ",".join(genre_tags((c.get("genre") or "").split("|"))),
            "cc": "US",
            "state": "California",
            "lang": "",
            "rank": int(str(c.get("listeners") or "0").strip() or 0),
            "search": (cid + " somafm soma fm internet radio " + (c.get("description") or "")).lower()[:300],
            "call": "", "band": "", "freq": "", "fcc": "",
            "source": "somafm",
        })
    return out


def icecast_stations():
    import xml.etree.ElementTree as ET
    path = os.path.join(SRC, "inet-icecast-yp.xml")
    if not os.path.exists(path):
        return []
    root = ET.parse(path).getroot()
    by_name = collections.defaultdict(list)
    hosts_per_name = collections.defaultdict(set)
    by_name_ogg = collections.defaultdict(list)  # Ogg streams: Vorbis or Opus, the directory doesn't say which
    hosts_per_name_ogg = collections.defaultdict(set)
    for e in root.findall("entry"):
        url = (e.findtext("listen_url") or "").strip()
        name = re.sub(r"\s+", " ", html.unescape(e.findtext("server_name") or "")).strip()
        kind = (e.findtext("server_type") or "").lower()
        if not url.startswith(("http://", "https://")) or not name:
            continue
        ogg = ("ogg" in kind or "vorbis" in kind) and not kind.startswith("video")
        if not ogg and not any(k in kind for k in ("mpeg", "mp3", "aac")):
            continue  # video, FLAC and the like
        genre = re.sub(r"\s+", " ", html.unescape(e.findtext("genre") or "")).strip()
        if NOT_INTERNET_RE.search(name) or re.search(r"scanner|police|fire|weather|ham radio|aviation|rail",
                                                     genre, re.I):
            continue
        if is_weather_url(url):
            continue  # weather radio under another name ("HotwX" at weatherUSA): not internet-only
        if len(norm_name(name)) < 3 and not re.search(r"[^\x00-\x7f]", name):
            continue
        try:
            br = int(e.findtext("bitrate") or 0)
        except ValueError:
            br = 0
        host = (urllib.parse.urlsplit(url).hostname or "").lower()
        if ogg:
            by_name_ogg[name_key(name)].append((name, url, genre, br, kind))
            hosts_per_name_ogg[name.lower()].add(host)
            continue
        by_name[name_key(name)].append((name, url, genre, br, kind))
        hosts_per_name[name.lower()].add(host)
    out = []
    for key, entries in by_name.items():
        if not key:
            continue
        name = entries[0][0]
        if len(hosts_per_name[name.lower()]) >= 3:
            continue  # a name many servers use: an encoder's default, not a station's own
        # one entry per station: its best MP3 stream first, then the rest
        entries.sort(key=lambda x: ("mpeg" not in x[4] and "mp3" not in x[4], -min(x[3], 320)))
        urls = []
        for x in entries:
            if x[1] not in urls:
                urls.append(x[1])
        tags = genre_tags(re.split(r"[,;/|]+", entries[0][2]), ICECAST_TAGS)
        out.append({
            "id": "icecast-" + key,
            "name": name,
            "urls": urls[:3],
            "homepage": "",
            "favicon": "",
            "tags": ",".join(tags),
            "cc": "",
            "state": "",
            "lang": "",
            "rank": 0,
            "search": ("icecast internet radio " + entries[0][2]).lower()[:200],
            "call": "", "band": "", "freq": "", "fcc": "",
            "source": "icecast",
        })
    # Stations heard here only in Ogg (no MP3 or AAC stream under their name; those keep just that stream).
    # The test tells Ogg Vorbis, which the app plays, from Ogg Opus, which it doesn't: only Vorbis is listed.
    for key, entries in by_name_ogg.items():
        if not key or key in by_name:
            continue
        name = entries[0][0]
        if len(hosts_per_name_ogg[name.lower()]) >= 3:
            continue  # a name many servers use: an encoder's default, not a station's own
        entries.sort(key=lambda x: -min(x[3], 320))
        urls = []
        for x in entries:
            if x[1] not in urls:
                urls.append(x[1])
        tags = genre_tags(re.split(r"[,;/|]+", entries[0][2]), ICECAST_TAGS)
        out.append({
            "id": "icecast-" + key,
            "name": name,
            "urls": urls[:3],
            "homepage": "",
            "favicon": "",
            "tags": ",".join(tags),
            "cc": "",
            "state": "",
            "lang": "",
            "rank": 0,
            "search": ("icecast internet radio ogg " + entries[0][2]).lower()[:200],
            "call": "", "band": "", "freq": "", "fcc": "",
            "source": "icecast",
        })
    return out


def internet_stations():
    out = somafm_stations() + lautfm_stations() + icecast_stations()
    # one entry per stream across the three sources (SomaFM, then laut.fm, then the Icecast directory)
    seen, keep = set(), []
    for st in out:
        keys = set()
        for u in st["urls"]:
            keys |= url_keys(u)
        if keys & seen:
            continue
        seen |= keys
        keep.append(st)
    return keep


def radio_browser_has(st, rb_urls, rb_names):
    for u in st["urls"]:
        if url_keys(u) & rb_urls:
            return True
    if st["source"] == "somafm":
        return norm_name(st["name"].replace(" (SomaFM)", "")) in rb_names
    return False


def radio_browser_whole_index():
    path = os.path.join(SRC, "rbindex-all.json")
    urls, names = set(), set()
    if os.path.exists(path):
        with open(path, encoding="utf-8") as fh:
            for u, ur, n in json.load(fh):
                urls |= url_keys(u)
                urls |= url_keys(ur)
                k = norm_name(n)
                if len(k) >= 6:
                    names.add(k)
                    names.add(re.sub(r"^somafm", "", k))
    return urls, names


# ---------------------------------------------------------------- leaving out what Radio Browser has

def url_keys(u):
    if not u:
        return set()
    u = u.strip()
    p = urllib.parse.urlsplit(u)
    host = (p.hostname or "").lower()
    path = p.path.rstrip("/;").lower()
    keys = {host + path}
    m = re.search(r"/(zc\d+)", path)
    if "revma.ihrhls.com" in host and m:
        keys.add("revma:" + m.group(1))
    if "streamtheworld.com" in host:
        mount = path.rsplit("/", 1)[-1]
        mount = re.sub(r"\.(aac|mp3|pls|m3u8|m3u|flv)$", "", mount)
        mount = re.sub(r"(aac|mp3|_sc)$", "", mount)
        if mount:
            keys.add("stw:" + mount)
    if "leanstream.co" in host:
        mount = re.sub(r"(-mp3|\.stream.*)$", "", path.strip("/").split("/")[-1])
        keys.add("lean:" + mount)
    if "securenetsystems.net" in host:
        keys.add("secnet:" + path.strip("/").split("/")[0])
    if "amperwave.net" in host:
        keys.add("amper:" + path.strip("/").split("/")[-1].replace(".m3u8", ""))
    if host.endswith("laut.fm"):
        m = re.search(r"^/([a-z0-9_-]+)", path)
        if m:
            keys.add("lautfm:" + m.group(1))
    if host.endswith("somafm.com"):
        m = re.search(r"^/([a-z0-9]+?)(?:\d+)?(?:-\d+-(?:mp3|aac|aacp))?(?:\.pls|\.m3u)?$", path)
        if m:
            keys.add("somafm:" + m.group(1))
    return keys


CALL_RE = re.compile(r"(?<![A-Z0-9])([KWC][A-Z]{2,3}|X[A-Z]{2,4})(?:[- ]?(FM|AM|LP|HD\s?-?\d))?(?![A-Z0-9])")


def radio_browser_index():
    idx_url, idx_call, idx_name = set(), set(), set()
    n = 0
    for f in glob.glob(os.path.join(SRC, "radiobrowser-*.json")):
        with open(f, encoding="utf-8") as fh:
            for s in json.load(fh):
                if not s.get("lastcheckok"):
                    continue  # the app hides stations Radio Browser marks broken: keep ours
                n += 1
                cc = (s.get("countrycode") or "").upper()
                for u in (s.get("url"), s.get("url_resolved")):
                    idx_url |= url_keys(u)
                state = (s.get("state") or "").strip()
                if cc == "US" and len(state) == 2:
                    state = US_STATES.get(state.upper(), state)
                text = (s.get("name") or "").upper()
                for m in CALL_RE.finditer(text):
                    hd = re.sub(r"[^0-9]", "", m.group(2) or "") if (m.group(2) or "").startswith("HD") else ""
                    idx_call.add((cc, m.group(1), hd, state.lower()))
                    for fm in re.findall(r"\b(\d{2,3}\.\d|\d{3,4})\b", text):
                        idx_call.add((cc, m.group(1), hd, "freq:" + fm))
                idx_name.add((cc, state.lower(), norm_name(s.get("name"))))
    log(f"Radio Browser: {n} working stations in those countries")
    return idx_url, idx_call, idx_name


def already_listed(st, idx):
    idx_url, idx_call, idx_name = idx
    for u in st["urls"]:
        if url_keys(u) & idx_url:
            return "stream"
    cc = st["cc"]
    hd = st["band"][2:] if st["band"].startswith("HD") else ""
    if st["call"]:
        if (cc, st["call"], hd, st["state"].lower()) in idx_call:
            return "call letters"
        if st["freq"] and (cc, st["call"], hd, "freq:" + st["freq"]) in idx_call:
            return "call letters"
        # A Radio Browser station filed without a country, with the same call letters and frequency in its name.
        if st["freq"] and ("", st["call"], hd, "freq:" + st["freq"]) in idx_call:
            return "call letters"
    base = st["name"].split(" (")[0]
    if (cc, st["state"].lower(), norm_name(base)) in idx_name and len(norm_name(base)) >= 5:
        return "name"
    return ""


# ---------------------------------------------------------------- testing the streams

_ctx = ssl.create_default_context()
_host_locks = collections.defaultdict(lambda: threading.BoundedSemaphore(6))
_host_locks["wxradio.org"] = threading.BoundedSemaphore(1)  # one stream at a time there, as its terms ask


def host_group(host):
    """laut.fm gives every station its own host name: all of them count as one server here."""
    host = host.lower()
    if host == "laut.fm" or host.endswith(".laut.fm"):
        return "laut.fm"
    return host


def probe(url, depth=0):
    """(ok, codec, bitrate, note). Reads the first few kilobytes, then hangs up."""
    try:
        p = urllib.parse.urlsplit(url)
        host = p.hostname
        if not host:
            return False, "", 0, "bad address"
        port = p.port or (443 if p.scheme == "https" else 80)
        path = (p.path or "/") + ("?" + p.query if p.query else "")
        with _host_locks[host_group(host)]:
            s = socket.create_connection((host, port), timeout=8)
            try:
                if p.scheme == "https":
                    s = _ctx.wrap_socket(s, server_hostname=host)
                s.settimeout(8)
                s.sendall((f"GET {path} HTTP/1.1\r\nHost: {host}\r\nUser-Agent: {UA}\r\nAccept: */*\r\n"
                           f"Icy-MetaData: 0\r\nConnection: close\r\n\r\n").encode())
                data = b""
                deadline = time.time() + 8
                while b"\r\n\r\n" not in data and len(data) < 32768 and time.time() < deadline:
                    chunk = s.recv(4096)
                    if not chunk:
                        break
                    data += chunk
                head, _, body = data.partition(b"\r\n\r\n")
                lines = head.decode("latin-1").split("\r\n")
                m = re.match(r"^(?:HTTP/\d(?:\.\d)?|ICY)\s+(\d{3})", lines[0] if lines else "")
                if not m:
                    return False, "", 0, "no answer"
                code = int(m.group(1))
                hdrs = {}
                for ln in lines[1:]:
                    k, _, v = ln.partition(":")
                    hdrs[k.strip().lower()] = v.strip()
                if 300 <= code < 400 and hdrs.get("location") and depth < 6:
                    nxt = urllib.parse.urljoin(url, hdrs["location"])
                else:
                    nxt = None
                    if code != 200:
                        return False, "", 0, f"HTTP {code}"
                    while len(body) < 4096 and time.time() < deadline:
                        chunk = s.recv(4096)
                        if not chunk:
                            break
                        body += chunk
            finally:
                s.close()
        if nxt:
            return probe(nxt, depth + 1)
        ctype = hdrs.get("content-type", "").lower()
        br = 0
        try:
            br = int(re.sub(r"[^0-9].*", "", hdrs.get("icy-br", "0") or "0") or 0)
        except ValueError:
            br = 0
        lead = body.lstrip()[:200].lower()
        if "mpegurl" in ctype or lead.startswith(b"#extm3u"):
            return True, "", br, "HLS"
        if "scpls" in ctype or lead.startswith(b"[playlist]"):
            m2 = re.search(rb"file1\s*=\s*(\S+)", body, re.I)
            if not m2 or depth >= 6:
                return False, "", 0, "empty playlist"
            return probe(m2.group(1).decode("latin-1"), depth + 1)
        if not br:  # Icecast: "ice-audio-info: ice-bitrate=128;..." or "bitrate=128"
            m3 = re.search(r"(?:^|;)\s*(?:ice-)?bitrate=(\d+)", hdrs.get("ice-audio-info", ""))
            br = int(m3.group(1)) if m3 else 0
        if "ogg" in ctype or "flac" in ctype or "opus" in ctype or "vorbis" in ctype or body[:4] == b"OggS":
            # Ogg: its first page says what's in it. The app plays Vorbis, not Opus or FLAC.
            at = body.find(b"\x01vorbis")
            if at >= 0:
                if not br and len(body) >= at + 24:
                    nominal = int.from_bytes(body[at + 20:at + 24], "little", signed=True)
                    br = nominal // 1000 if 0 < nominal < 2000000 else 0
                return True, "OGG", br, "Ogg Vorbis"
            if b"OpusHead" in body[:512]:
                return True, "OPUS", br, "Ogg Opus"
            if b"\x7fFLAC" in body[:512] or body[:4] == b"fLaC" or "flac" in ctype:
                return True, "FLAC", br, "FLAC"
            return len(body) >= 512, "", br, "Ogg, contents unknown"
        if "aac" in ctype or "mp4" in ctype:
            return len(body) >= 512, "AAC+" if "aacp" in ctype else "AAC", br, ctype
        if "mpeg" in ctype or body[:3] == b"ID3" or (len(body) > 2 and body[0] == 0xFF and (body[1] & 0xE0) == 0xE0):
            return len(body) >= 512, "MP3", br, ctype
        if ctype.startswith("audio/"):
            return len(body) >= 512, "", br, ctype
        return False, "", 0, "not audio: " + (ctype or "no type")
    except Exception as e:  # noqa: BLE001 (any network trouble means the stream didn't answer)
        return False, "", 0, type(e).__name__


def plays(c):
    """A tested stream the app plays: MP3, AAC, HLS, other audio, or Ogg Vorbis (not Opus or FLAC)."""
    if not c or not c.get("ok"):
        return False
    codec = c.get("codec") or ""
    if codec == "OGG":
        return c.get("note") == "Ogg Vorbis"
    return codec not in ("OPUS", "FLAC")


def stale(c):
    """Tested before the test looked inside Ogg streams: tested again."""
    return bool(c) and c.get("codec") == "OGG" and c.get("note") == "Ogg"


def check_all(stations):
    checks = {}
    if os.path.exists(CHECKS):
        with open(CHECKS) as fh:
            checks = json.load(fh)
    for rnd in range(3):
        urls = []
        for st in stations:
            tried = [u for u in st["urls"][:3] if u in checks and not stale(checks[u])]
            if any(plays(checks[u]) for u in tried):
                continue
            nxt = next((u for u in st["urls"][:3] if u not in checks or stale(checks[u])), None)
            if nxt and nxt not in urls:
                urls.append(nxt)
        if not urls:
            break
        log(f"round {rnd + 1}: testing {len(urls)} stream addresses...")
        done = 0
        t0 = time.time()
        lfm = [u for u in urls if host_group(urllib.parse.urlsplit(u).hostname or "") == "laut.fm"]
        rest = [u for u in urls if host_group(urllib.parse.urlsplit(u).hostname or "") != "laut.fm"]
        with concurrent.futures.ThreadPoolExecutor(max_workers=42) as ex, \
                concurrent.futures.ThreadPoolExecutor(max_workers=6) as ex_lfm:
            futs = {ex.submit(probe, u): u for u in rest}
            futs.update({ex_lfm.submit(probe, u): u for u in lfm})
            for f in concurrent.futures.as_completed(futs):
                u = futs[f]
                ok, codec, br, note = f.result()
                checks[u] = {"ok": ok, "codec": codec, "bitrate": br, "note": note, "when": int(time.time())}
                done += 1
                if done % 500 == 0:
                    log(f"  {done} of {len(urls)} tested, {time.time() - t0:.0f} s")
                    with open(CHECKS, "w") as fh:
                        json.dump(checks, fh)
        with open(CHECKS, "w") as fh:
            json.dump(checks, fh)
        log(f"  {sum(1 for u in urls if checks[u]['ok'])} of {len(urls)} answered with audio, "
            f"{sum(1 for u in urls if plays(checks[u]))} with audio the app plays")
    return checks


# ---------------------------------------------------------------- writing the data file

def pack_url(u):
    u = u.replace("~", "~~")  # a real "~" is written twice
    for i, p in enumerate(PREFIXES):
        if p in u and (u.startswith(p) or p.startswith(".")):
            return u.replace(p, "~" + PREFIX_CODES[i], 1)
    return u


def c_escape(s):
    out = []
    for b in s.encode("utf-8"):
        if b == 0x22:
            out.append('\\"')
        elif b == 0x5C:
            out.append("\\\\")
        elif b == 0x0A:
            out.append("\\n")
        elif b == 0x09:
            out.append("\\t")
        elif 0x20 <= b < 0x7F:
            out.append(chr(b))
        else:
            out.append("\\%03o" % b)
    return "".join(out)


def clean_field(s):
    return re.sub(r"[\t\r\n]+", " ", s or "").strip()


def wx_id(url):
    """A weather stream's id, from its address: wxradio.org/ND-Bismarck-WXL78 -> wxNDBismarckWXL78; the same name
    on another server gets that server's name in front, so the two never share an id."""
    host = (urllib.parse.urlsplit(url).hostname or "").lower()
    tail = re.sub(r"[^A-Za-z0-9]", "", url.rsplit("/", 1)[-1])[:40]
    pre = "" if host.endswith("wxradio.org") else re.sub(r"[^A-Za-z0-9]", "", host.split(".")[0])[:12]
    return "wx" + pre + tail


def write_catalog(rows, stats):
    rows.sort(key=lambda r: (r["cc"], r["state"], r["name"].lower()))
    seen = collections.Counter()
    for r in rows:  # ids stay unique whatever the sources do (favorites keep a station by its id)
        seen[r["id"]] += 1
        if seen[r["id"]] > 1:
            r["id"] = f"{r['id']}-{seen[r['id']]}"
    lines = []
    for r in rows:
        f = [r["id"], r["name"], pack_url(r["url"]), pack_url(r["homepage"]), pack_url(r["favicon"]), r["tags"],
             r["cc"], r["state"], r["lang"], r["codec"], str(r["bitrate"] or ""), str(r["rank"] or ""), r["search"],
             r.get("flags", "")]
        lines.append("\t".join(clean_field(x) for x in f))
    text = "\n".join(lines) + "\n"
    today = datetime.date.today().isoformat()
    with open(OUT, "w", encoding="utf-8") as fh:
        fh.write("// Generated by tools/build_station_catalog.py on " + today + ". Do not edit: run the tool again.\n")
        fh.write("// " + stats + "\n")
        fh.write("// One station per line, tab-separated: id, name, stream, homepage, logo, tags, country code, state,\n")
        fh.write("// language, codec, bitrate, audience rank, words to search, flags (r: Radio Browser has it too).\n")
        fh.write("// ~0..~9 and ~A..~Z abbreviate common address parts.\n")
        fh.write('#include "catalog.h"\n\nnamespace wd {\n\n')
        fh.write("extern const int kStationCatalogCount = %d;\n" % len(rows))
        fh.write('extern const char kStationCatalogDate[] = "%s";\n' % today)
        fh.write("extern const char kStationCatalogText[] =\n")
        line = ""
        for ch_line in text.splitlines(keepends=True):
            esc = c_escape(ch_line)
            fh.write('    "' + esc + '"\n')
        fh.write("    ;\n\n}  // namespace wd\n")
    log(f"wrote {os.path.relpath(OUT, ROOT)}: {len(rows)} stations, {os.path.getsize(OUT) // 1024} KB")


def main():
    args = set(sys.argv[1:])
    if "--fetch" in args:
        fetch()
    if "--fetch" in args or "--fetch-internet" in args:
        fetch_internet()
    if "--fetch" in args or "--fetch-weather" in args:
        fetch_weather()
    tx = wx_transmitters()
    wx = weather_stations(tx)
    wx += more_weather_stations(tx, {wx_stream_key(u) for st in wx for u in st["urls"]})
    added, added_wx = added_stations(tx, wx)
    wx += added_wx
    stations = iheart_stations() + wx
    per_wx = collections.Counter(s["source"] for s in wx)
    log(f"{len(stations)} stations in the lists ({len(wx)} weather radio streams: {dict(per_wx)})")
    for st in wx:  # weather radio servers are volunteers': one test at a time each (GWES: two)
        for u in st["urls"]:
            h = host_group(urllib.parse.urlsplit(u).hostname or "")
            if h not in _host_locks:
                _host_locks[h] = threading.BoundedSemaphore(2 if h.endswith("gwes-cdn.net") else 1)
    idx = radio_browser_index()
    keep, why = [], collections.Counter()
    for st in stations:
        # Weather radio: left out only when Radio Browser has the same stream (another stream of the same
        # transmitter is a second way to hear it).
        w = already_listed(st, idx) if st["source"] not in WEATHER_SOURCES else (
            "stream" if any(url_keys(u) & idx[0] for u in st["urls"]) else "")
        if w:
            why[w] += 1
        else:
            keep.append(st)
    log(f"already in Radio Browser: {sum(why.values())} ({dict(why)}); new: {len(keep)}")
    inet = internet_stations()
    rb_urls, rb_names = radio_browser_whole_index()
    have = 0
    for st in inet:
        if radio_browser_has(st, rb_urls | idx[0], rb_names):
            st["flags"] = "r"
            have += 1
    per_source = collections.Counter(s["source"] for s in inet)
    log(f"internet-only stations: {len(inet)} ({dict(per_source)}); Radio Browser has {have} of them too")
    keep += inet
    dup = added_duplicates(added, keep, idx)
    for st in added:
        if st["id"] in dup:
            log(f"  added by hand, but already listed: {st['name']} ({dup[st['id']]})")
    added = [st for st in added if st["id"] not in dup]
    keep += added
    n_added = len(added) + sum(1 for st in keep if st.get("added") and st["source"] in WEATHER_SOURCES)
    log(f"added by hand: {n_added} ({len(added)} stations, {n_added - len(added)} weather radio streams)")
    checks = {}
    if os.path.exists(CHECKS):
        with open(CHECKS) as fh:
            checks = json.load(fh)
    if "--check" in args:
        checks = check_all(keep)
    elif "--check-added" in args or "--check-new" in args:
        new = "--check-new" in args
        todo = [st for st in keep if st.get("added") or any(stale(checks.get(u)) for u in st["urls"][:3]) or
                (new and not any(u in checks for u in st["urls"][:3]))]
        log(f"testing {len(todo)} stations: added by hand, tested before Ogg Vorbis played"
            + (", or never tested" if new else ""))
        checks = check_all(todo)
    rows, dead, added_quiet, added_off = [], 0, [], []
    groups = collections.OrderedDict()
    for st in sorted(keep, key=lambda s: -s["rank"]):
        good = None
        for u in st["urls"][:3]:
            c = checks.get(u)
            if plays(c):
                good = (u, c)
                break
        if not good and st.get("added"):
            tested = [checks.get(u) for u in st["urls"][:3] if checks.get(u)]
            if any(c["ok"] for c in tested):  # it answered, with sound the app can't play (Opus, FLAC)
                added_off.append(st["name"])
            else:  # added by hand: it stays, though it didn't answer this time (it may come back)
                good = (st["urls"][0], {"codec": st.get("codec_guess", ""), "bitrate": 0})
                added_quiet.append(st["name"])
        if not good:
            dead += 1
            continue
        u, c = good
        st = dict(st)
        st["url"], st["codec"], st["bitrate"] = u, c["codec"], c["bitrate"]
        groups.setdefault((u, st["state"], st["cc"]), []).append(st)
    merged = 0
    for (u, state, cc), g in groups.items():
        top = dict(g[0])
        if top["source"] in INTERNET_SOURCES:
            g = [x for x in g if x["source"] in INTERNET_SOURCES][:1] or g[:1]
            top = dict(g[0])
        if len(g) > 1:  # one stream heard on several transmitters (K-LOVE, simulcasts): one entry for the state
            merged += len(g) - 1
            def bare(n):
                n = n.split(" (")[0]
                n = re.sub(r"^\d{2,4}(\.\d)?\s*(FM|AM)?\s*[-/&]?\s*", "", n)
                return re.sub(r"\s+\d{2,4}(\.\d)?$", "", n).strip()
            names = {bare(x["name"]).lower() for x in g}
            where = state or COUNTRY_NAMES.get(cc, cc)
            if len(names) == 1 and bare(top["name"]):
                top["name"] = f"{bare(top['name'])} ({len(g)} stations in {where})"
            else:
                top["name"] = top["name"] + f" (and {len(g) - 1} more in {where})"
            words = []
            for x in g:
                for w in x["search"].split():
                    if w not in words:
                        words.append(w)
            top["search"] = " ".join(words)[:600]
        rows.append(top)
    log(f"{merged} transmitters of a stream already listed in the same state were folded into one entry")
    for n in added_quiet:
        log(f"  added by hand, didn't answer when tested, stays listed: {n}")
    for n in added_off:
        log(f"  added by hand, LEFT OUT: its sound is a kind the app can't play: {n}")
    # Weather radio: a transmitter can be heard through several volunteers' streams. WXRadio's keep their names;
    # another stream of a transmitter takes the same name (WXRadio's way of naming the town, when it has one)
    # and says whose it is when that name is taken: "NOAA Weather Radio KEC61, Mobile, 162.550 MHz (GWES stream)".
    wx_base, wx_place = {}, {}
    for r in rows:
        if r["source"] == "wxradio" and r.get("call"):
            wx_base.setdefault(r["call"], re.sub(r" \([a-z]+ stream\)$", "", r["name"]))
            wx_place.setdefault(r["call"], (r["cc"], r["state"]))
    for r in rows:  # one transmitter's streams in the same state's list
        if r["source"] in WX_NEW_SOURCES and r.get("call") in wx_place:
            r["cc"], r["state"] = wx_place[r["call"]]
    used = {r["name"].lower() for r in rows if r["source"] not in WX_NEW_SOURCES}
    labeled = 0
    for r in sorted((r for r in rows if r["source"] in WX_NEW_SOURCES),
                    key=lambda r: (WX_PRIORITY[r["source"]], r["id"])):
        base, prov = r["name"], r["wx_provider"]
        if r.get("call") in wx_base and not r["name"].endswith("(Spanish)"):
            base = wx_base[r["call"]]
        for cand in [base, f"{base} ({prov} stream)", f"{base} (second {prov} stream)",
                     f"{base} (third {prov} stream)"] + [f"{base} ({prov} stream {k})" for k in range(4, 30)]:
            if cand.lower() not in used:
                r["name"] = cand
                break
        labeled += r["name"] != base
        used.add(r["name"].lower())
    log(f"{labeled} weather radio streams say whose they are, beside another stream of the same transmitter")
    # Two entries never share a name, whatever the capitals: say which is which ("KMBZ-AM" and "KMBZ-FM";
    # laut.fm stations by their laut.fm address, "I FM (laut.fm/ifm)"; else "stream 2").
    by_name = collections.defaultdict(list)
    for r in rows:
        by_name[r["name"].lower()].append(r)
    renamed = 0
    for g in by_name.values():
        if len(g) < 2:
            continue
        renamed += len(g)
        if all(r["source"] == "lautfm" for r in g):
            for r in g:
                r["name"] = re.sub(r" \(laut\.fm\)$", "", r["name"]) + f" (laut.fm/{r['id'][len('lautfm-'):]})"
            continue
        labels = [f"{r['call']}-{r['band']}" if r.get("call") and r.get("band") in ("AM", "FM") else "" for r in g]
        if all(labels) and len(set(labels)) == len(g):
            for r, lab in zip(g, labels):
                n = r["name"]
                m = re.search(r"\(([^()]*)\)$", n)
                if m:
                    inner = m.group(1)
                    if inner.split(",")[0].strip() == r["call"]:
                        inner = inner.split(",", 1)[1].strip() if "," in inner else ""
                    r["name"] = n[:m.start()] + "(" + lab + (", " + inner if inner else "") + ")"
                else:
                    r["name"] = f"{n} ({lab})"
        else:
            for k, r in enumerate(g[1:], 2):
                r["name"] = f"{r['name']} (stream {k})"
    log(f"{renamed} entries that shared a name now say which is which")
    clash = collections.Counter(r["name"].lower() for r in rows)
    same = [n for n, c in clash.items() if c > 1]
    if same:
        raise SystemExit(f"names still shared: {same[:10]}")
    per = collections.Counter(r["cc"] for r in rows if r["source"] not in INTERNET_SOURCES)
    inet_per = collections.Counter(r["source"] for r in rows if r["source"] in INTERNET_SOURCES)
    wx_per = collections.Counter(r["source"] for r in rows if r["source"] in WEATHER_SOURCES)
    wx_calls = {r["call"] for r in rows if r["source"] in WEATHER_SOURCES and r.get("call")}
    stats = (f"{len(rows)} stations: " + ", ".join(f"{k} {v}" for k, v in per.most_common()) +
             f"; {sum(wx_per.values())} NOAA weather streams from {len(wx_calls)} transmitters (WXRadio "
             f"{wx_per['wxradio']}, GWES {wx_per['wx-gwes']}, weatherUSA {wx_per['wx-weatherusa']}, volunteers' "
             f"servers {wx_per['wx-other']}); internet-only: " +
             ", ".join(f"{k} {v}" for k, v in inet_per.most_common()) +
             f"; added by hand: {sum(1 for r in rows if r.get('added'))} ({len(added_quiet)} of them didn't answer "
             f"when tested and stay listed); {dead} left out because their stream didn't answer when tested")
    log(stats)
    write_catalog(rows, stats)


if __name__ == "__main__":
    main()
