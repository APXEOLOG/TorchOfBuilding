"""Polite scraper for tlidb.com that turns pages into JSON for the TorchOfBuilding engine.

Every page is fetched at most once and cached under data/raw/en/, so re-running parsers
costs nothing and a new season only needs `--refresh`. Requests are spaced out
(default 2 s) and identify the tool in the User-Agent.

Usage:
    python tlidb_scraper.py page Ice_Shot            # fetch + dump one page's parsed JSON
    python tlidb_scraper.py skills                   # all active skills -> data/json/active_skills.json
    python tlidb_scraper.py traits                   # all hero trait trees -> data/json/hero_traits.json
    python tlidb_scraper.py boards                   # all talent panels -> data/json/talent_boards.json
    python tlidb_scraper.py tables Talent            # generic table dump of any index page
    python tlidb_scraper.py --delay 6 ids            # game ids of bases, legendaries, affixes -> data/json/item_ids.json
    python tlidb_scraper.py --delay 6 canvas         # Noble/Magnificent support tiers -> skills.json "tiers"
    python tlidb_scraper.py minions                  # Synthetic Troop minion skills + stat table -> data/json/minions.json
"""

from __future__ import annotations

import argparse
import json
import re
import sys
import time
import urllib.robotparser
from dataclasses import dataclass, field
from pathlib import Path

import requests
from bs4 import BeautifulSoup, NavigableString, Tag

BASE_URL = "https://tlidb.com"
LANG = "en"
USER_AGENT = "TorchOfBuilding-scraper/0.1 (offline TLI build planner; polite, cached)"

REPO_ROOT = Path(__file__).resolve().parents[2]
RAW_DIR = REPO_ROOT / "data" / "raw" / LANG
JSON_DIR = REPO_ROOT / "data" / "json"


# ---------------------------------------------------------------------------
# Fetching
# ---------------------------------------------------------------------------

@dataclass
class Fetcher:
    delay: float = 2.0
    refresh: bool = False
    _last: float = 0.0
    _session: requests.Session = field(default_factory=requests.Session)
    _robots: urllib.robotparser.RobotFileParser | None = None

    def __post_init__(self) -> None:
        self._session.headers["User-Agent"] = USER_AGENT

    def _allowed(self, url: str) -> bool:
        if self._robots is None:
            # Fetched with our session: RobotFileParser.read() uses urllib's default UA, which
            # Cloudflare rejects, and a 403 there is treated as "disallow everything".
            resp = self._session.get(f"{BASE_URL}/robots.txt", timeout=30)
            resp.raise_for_status()
            self._robots = urllib.robotparser.RobotFileParser()
            self._robots.parse(resp.text.splitlines())
        return self._robots.can_fetch(USER_AGENT, url)

    def get(self, slug: str) -> str:
        """A page by slug ("Craft"), or by site path ("/cache/en/Torchlight_Hyperlink_hover/<hash>",
        the hover cards behind Hyperlink entries)."""
        # Site paths and query links ("?s=Hyperlink%2F2018", a Module's affix hovers) are cached under a safe name.
        name = re.sub(r"[^\w.-]+", "_", slug.strip("/")) if slug.startswith("/") or "?" in slug else slug
        path = RAW_DIR / f"{name}.html"
        if path.exists() and not self.refresh:
            return path.read_text(encoding="utf-8")

        url = f"{BASE_URL}{slug}" if slug.startswith("/") else f"{BASE_URL}/{LANG}/{slug}"
        if not self._allowed(url):
            raise RuntimeError(f"robots.txt disallows {url}")

        for attempt in range(5):
            wait = self.delay - (time.monotonic() - self._last)
            if wait > 0:
                time.sleep(wait)
            self._last = time.monotonic()
            resp = self._session.get(url, timeout=30)
            if resp.status_code == 200:
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_text(resp.text, encoding="utf-8")
                return resp.text
            if resp.status_code in (429, 500, 502, 503, 504):
                backoff = self.delay * (2 ** (attempt + 1))
                print(f"  {resp.status_code} on {slug}, backing off {backoff:.0f}s", file=sys.stderr)
                time.sleep(backoff)
                continue
            raise RuntimeError(f"HTTP {resp.status_code} for {url}")
        raise RuntimeError(f"giving up on {url}")


# ---------------------------------------------------------------------------
# Generic helpers
# ---------------------------------------------------------------------------

def text_lines(el: Tag) -> list[str]:
    """Visible text of an element, one entry per <br>/<hr>-separated line."""
    el = BeautifulSoup(str(el), "html.parser")
    for br in el.find_all(["br", "hr"]):
        br.replace_with("\n")
    raw = el.get_text("", strip=False)
    return [re.sub(r"\s+", " ", ln).strip() for ln in raw.split("\n") if ln.strip()]


def card_header(card: Tag) -> str:
    header = card.find(class_="card-header")
    return re.sub(r"\s+", " ", header.get_text(" ", strip=True)) if header else ""


def parse_tables(html: str) -> list[dict]:
    """Every titled card table on a page: {header, columns, rows:[{col: {text, links}}]}."""
    soup = BeautifulSoup(html, "html.parser")
    out = []
    for table in soup.find_all("table"):
        card = table.find_parent(class_="card")
        columns = [th.get_text(" ", strip=True) for th in table.select("thead th")]
        rows = []
        for tr in table.select("tbody tr"):
            cells = tr.find_all("td")
            row = {}
            for i, td in enumerate(cells):
                col = columns[i] if i < len(columns) else f"col{i}"
                row[col] = {
                    "text": text_lines(td),
                    "links": [a["href"] for a in td.find_all("a", href=True)],
                }
            rows.append(row)
        out.append({"header": card_header(card) if card else "", "columns": columns, "rows": rows})
    return out


def _is_entry_link(href: str) -> bool:
    return not href.startswith(("http", "/", "#"))


def index_links(html: str) -> list[str]:
    """Entry slugs listed on an index page.

    tlidb uses two layouts: tables (first link per row) and card lists
    (`div.flex-grow-1 > a`, e.g. the Hero page).
    """
    slugs: list[str] = []
    tables = parse_tables(html)
    for t in tables:
        for row in t["rows"]:
            for cell in row.values():
                links = [l for l in cell["links"] if _is_entry_link(l)]
                if links:
                    slugs.append(links[0])
                    break
    if not slugs:
        soup = BeautifulSoup(html, "html.parser")
        for body in soup.select("div.d-flex > div.flex-grow-1"):
            a = body.find("a", href=True, recursive=False)
            if a and _is_entry_link(a["href"]):
                slugs.append(a["href"])
    return list(dict.fromkeys(slugs))


# ---------------------------------------------------------------------------
# Page parsers
# ---------------------------------------------------------------------------

PCT = re.compile(r"(-?\d+(?:\.\d+)?)%")


def parse_skill(slug: str, html: str) -> dict:
    soup = BeautifulSoup(html, "html.parser")
    card = soup.select_one("div.card.popupItem")
    if card is None:
        raise ValueError(f"{slug}: no skill card found")

    ver = card.select_one(".item_ver")
    skill: dict = {
        "slug": slug,
        "name": card.select_one(".card-title").get_text(strip=True),
        "season": ver.get_text(strip=True) if ver else "",
        "tags": [s.get_text(strip=True) for s in card.select("span.tag")],
        "stats": {},
        "description": [],
    }

    restrict = card.select_one('[data-block="weapon_restrict_description"]')
    if restrict:
        skill["restriction"] = restrict.get_text(strip=True)

    for row in card.select("div.d-flex.justify-content-center"):
        parts = [d.get_text(strip=True) for d in row.find_all("div", recursive=False)]
        if len(parts) == 2:
            skill["stats"][parts[0].rstrip(":")] = parts[1]

    # The last explicitMod blocks are the "Details" view; keep all for now.
    for mod in card.select("div.explicitMod"):
        skill["description"].append(text_lines(mod))

    info = soup.find(string=re.compile(r"^\s*id:\s*\d+"))
    if info:
        skill["id"] = int(re.search(r"\d+", info).group())

    levels = []
    for table in soup.find_all("table"):
        heads = [th.get_text(strip=True).lower() for th in table.select("thead th")]
        if heads[:1] != ["level"]:
            continue
        for tr in table.select("tbody tr"):
            tds = tr.find_all("td")
            if len(tds) < 2:
                continue
            entry: dict = {"level": int(tds[0].get_text(strip=True))}
            eff = tds[1].select_one('[data-source="damage_effective"]')
            if eff and (m := PCT.search(eff.get_text())):
                entry["added_damage_effectiveness"] = float(m.group(1))
            des = tds[1].select_one('[data-source="des"]')
            entry["text"] = text_lines(des or tds[1])
            levels.append(entry)
        break
    skill["levels"] = levels
    return skill


def parse_hero_trait(slug: str, html: str) -> dict:
    """Hero trait page: every trait node with its required level and per-level modifier text.

    Nodes sharing a required level are the options of one choice tier.
    """
    soup = BeautifulSoup(html, "html.parser")
    nodes = []
    for name_el in soup.select("div.fw-bold[data-id]"):
        body = name_el.parent
        req = re.search(r"Require lv\s*(\d+)", body.get_text(" ", strip=True))
        levels = []
        for tier in body.select("[data-tier-content]"):
            level = {
                "level": int(tier["data-tier-content"]),
                "affix": [ln for el in tier.select('[data-src="affix"]') for ln in text_lines(el)],
                "server_affix": [ln for el in tier.select('[data-src="server_affix"]') for ln in text_lines(el)],
            }
            # Sage's Scent Bottle Ingredients ("Damage Ingredient" > "Scattered Spore: ..."), one list per kind.
            ingredients = []
            for kind in tier.select("div.herbList > ul > li"):
                label = kind.find(string=True, recursive=False)
                for item in kind.select("ul > li"):
                    name, _, text = item.get_text("", strip=False).strip().partition(":")
                    ingredients.append({"kind": (label or "").strip(), "name": name.strip(),
                                        "text": " ".join(text.split())})
            if ingredients:
                level["ingredients"] = ingredients
            levels.append(level)
        nodes.append({
            "id": int(name_el["data-id"]),
            "name": name_el.get_text(strip=True),
            "required_level": int(req.group(1)) if req else None,
            "levels": levels,
        })

    tiers: dict[int, list[str]] = {}
    for n in nodes:
        if n["required_level"] is not None:
            tiers.setdefault(n["required_level"], []).append(n["name"])

    # Some heroes (e.g. Youga: The Ultimate One) use a trait tree instead of level tiers. The tree
    # SVG joins nodes with lines whose data-id is "c<parent id>-<child id>".
    tree_links = []
    tree = soup.select_one("svg#passive_skill_tree")
    if tree:
        for line in tree.select("line[data-id]"):
            m = re.fullmatch(r"c(\d+)-(\d+)", line["data-id"])
            if m:
                tree_links.append({"parent": int(m.group(1)), "child": int(m.group(2))})

    portrait_link = soup.select_one("div.card-body div.flex-grow-1 > a[href]")
    return {
        "slug": slug,
        "hero": portrait_link.get_text(strip=True) if portrait_link else "",
        "nodes": nodes,
        "tiers": {str(k): v for k, v in sorted(tiers.items())},
        "tree_links": tree_links,
    }


BOARD_X0, BOARD_DX = 96, 128      # node centre x for column 0, spacing between columns
BOARD_Y0, BOARD_DY = 80, 96       # node centre y for row 0, spacing between rows
POINTS_PER_COLUMN = 3             # column c needs 3*c points spent in the panel


def _tooltip(el: Tag) -> tuple[str, list[str]]:
    """Name and modifier lines from a board node's data-bs-title tooltip HTML."""
    tip = BeautifulSoup(el.get("data-bs-title", ""), "html.parser")
    name_el = tip.select_one(".sp-node-name")
    attr = tip.select_one('[data-source="attr"]')
    return (name_el.get_text(strip=True) if name_el else "", text_lines(attr) if attr else [])


def _prophecy(el: Tag) -> list[str]:
    """A Legendary Medium node's alternate version, which Prophecy of Revelation (Thea's trait) swaps in on the
    4th talent page (owner, 2026-11-10): tlidb's tooltip has it in a second block marked "prophecy"."""
    tip = BeautifulSoup(el.get("data-bs-title", ""), "html.parser")
    alt = tip.select_one(".mt-2 [data-source=\"attr\"]")
    return text_lines(alt) if alt and tip.select_one(".prophecy") else []


def parse_talent_board(slug: str, html: str) -> dict:
    """A god/goddess talent panel: core talent options and the 7x5 node grid.

    tlidb draws each panel as an SVG. Core talents sit above the grid (y < 0) under a text label
    giving the panel points needed. Grid nodes sit at (BOARD_X0 + col*BOARD_DX, BOARD_Y0 + row*BOARD_DY)
    with their max points written at (cx+22, cy+26). Lines join a node to its prerequisite on the left.
    """
    soup = BeautifulSoup(html, "html.parser")
    svg = next((s for s in soup.find_all("svg") if s.select_one("g.nodes")), None)
    if svg is None:
        raise ValueError(f"{slug}: no talent board svg")

    texts = [(float(t["x"]), float(t["y"]), t.get_text(strip=True)) for t in svg.select("text.level_up_time")]
    core_labels = sorted((x, int(v)) for x, y, v in texts if y < 0 and v.isdigit())
    point_labels = {(round(x), round(y)): int(v) for x, y, v in texts if y >= 0 and v.isdigit()}

    core = []
    for img in svg.select("g.nodes > image"):
        x, y = float(img["x"]), float(img["y"])
        if y >= 0:
            continue
        name, mods = _tooltip(img)
        label = [pts for lx, pts in core_labels if lx <= x + 32]
        core.append({"name": name, "mods": mods, "required_points": label[-1] if label else None})

    nodes = []
    for circle in svg.select("g.nodes > circle.talent_bg"):
        cx, cy = float(circle["cx"]), float(circle["cy"])
        col = round((cx - BOARD_X0) / BOARD_DX)
        row = round((cy - BOARD_Y0) / BOARD_DY)
        img = circle.find_next_sibling("image")
        name, mods = _tooltip(img) if img else ("", [])
        kind = next((c.replace("talent_type", "") for c in circle.get("class", []) if c.startswith("talent_type")), "")
        node = {
            "col": col,
            "row": row,
            "required_points": col * POINTS_PER_COLUMN,
            "max_points": point_labels.get((round(cx + 22), round(cy + 26))),
            "type": int(kind) if kind.isdigit() else None,
            "name": name,
            "mods": mods,
        }
        if img and (alt := _prophecy(img)):
            node["prophecy_mods"] = alt
        nodes.append(node)

    links = []
    for line in svg.select("g.connections > line"):
        x1, y1, x2, y2 = (float(line[a]) for a in ("x1", "y1", "x2", "y2"))
        # Lines run from the right node's left edge (x1) back to the left node's right edge (x2).
        to = (round((x1 + 32 - BOARD_X0) / BOARD_DX), round((y1 - 2 - BOARD_Y0) / BOARD_DY))
        frm = (round((x2 - 32 - BOARD_X0) / BOARD_DX), round((y2 - 2 - BOARD_Y0) / BOARD_DY))
        links.append({"from": list(frm), "to": list(to)})

    header = soup.select_one(".card-header")
    return {
        "slug": slug,
        "name": header.get_text(" ", strip=True).split("/")[0].strip() if header else slug,
        "core_talents": core,
        "nodes": sorted(nodes, key=lambda n: (n["col"], n["row"])),
        "links": links,
    }


# ---------------------------------------------------------------------------
# Commands
# ---------------------------------------------------------------------------

def write_json(name: str, data) -> Path:
    JSON_DIR.mkdir(parents=True, exist_ok=True)
    path = JSON_DIR / name
    path.write_text(json.dumps(data, indent=1, ensure_ascii=False), encoding="utf-8")
    print(f"wrote {path} ({len(data) if hasattr(data, '__len__') else 1} entries)")
    return path


def cmd_page(f: Fetcher, slug: str) -> None:
    html = f.get(slug)
    soup = BeautifulSoup(html, "html.parser")
    if soup.select_one("div.card.popupItem"):
        data = parse_skill(slug, html)
    elif soup.select_one("div.fw-bold[data-id]"):
        data = parse_hero_trait(slug, html)
    else:
        data = {"slug": slug, "tables": parse_tables(html)}
    print(json.dumps(data, indent=1, ensure_ascii=False))


def cmd_skills(f: Fetcher, index_slug: str, out_name: str) -> None:
    slugs = index_links(f.get(index_slug))
    print(f"{index_slug}: {len(slugs)} entries")
    skills, failures = [], []
    for i, slug in enumerate(slugs, 1):
        print(f"[{i}/{len(slugs)}] {slug}")
        try:
            skills.append(parse_skill(slug, f.get(slug)))
        except Exception as e:  # keep going; report at the end
            failures.append({"slug": slug, "error": str(e)})
    write_json(out_name, skills)
    if failures:
        write_json(out_name.replace(".json", "_failures.json"), failures)


def cmd_traits(f: Fetcher) -> None:
    # Trait entries on the Hero page are labelled "<Hero> | <Trait>" (newer ones "<Hero>|<Trait>", no spaces).
    soup = BeautifulSoup(f.get("Hero"), "html.parser")
    slugs = list(dict.fromkeys(
        a["href"] for a in soup.select("div.flex-grow-1 > a[href]")
        if "|" in a.get_text() and _is_entry_link(a["href"])
    ))
    print(f"Hero: {len(slugs)} trait pages")
    traits = []
    for i, slug in enumerate(slugs, 1):
        print(f"[{i}/{len(slugs)}] {slug}")
        traits.append(parse_hero_trait(slug, f.get(slug)))
    write_json("hero_traits.json", traits)


def cmd_skillpages(f: Fetcher, slugs: list[str]) -> None:
    """Parse the given skill/support pages and merge them into data/json/skills.json (keyed by name)."""
    path = JSON_DIR / "skills.json"
    existing = json.loads(path.read_text(encoding="utf-8")) if path.exists() else {}
    for slug in slugs:
        s = parse_skill(slug, f.get(slug))
        existing[s["name"]] = s
        print(f"  {s['name']}: {len(s['levels'])} levels")
    write_json("skills.json", existing)


def parse_alternate_youga(html: str) -> dict:
    """Alternate Spacetime Youga: per-skill bonus lines granted while Selves of All Realms is active."""
    soup = BeautifulSoup(html, "html.parser")
    effects: dict[str, list[str]] = {}
    for body in soup.select("div.d-flex > div.flex-grow-1"):
        # Each entry is a skill-name link followed by its effect text (one line per <br>).
        name_el = body.find("a")
        if not name_el:
            continue
        name = name_el.get_text(strip=True)
        name_el.extract()
        lines = text_lines(body)
        if lines:
            effects[name] = lines
    return effects


SKILL_INDEXES = [
    "Active_Skill", "Support_Skill", "Passive_Skill", "Activation_Medium_Skill",
    "Magnificent_Support_Skill", "Noble_Support_Skill", "Modularization_Skill",
    "Tartarus_Skill", "Origin_Tartarus_Skill",
]


def parse_legendary(slug: str, html: str) -> dict:
    """Legendary gear page: one modifier list per variant card ("" = normal, "Corroded", ...)."""
    soup = BeautifulSoup(html, "html.parser")
    h1 = soup.find("h1")
    name = h1.get_text(strip=True) if h1 else slug
    # A page can also show related items' cards with no header (Phantom's lists Despised Shadow and Frantic Shadow,
    # a Shadow Strike dagger): their titles name the other item, and none of their lines are this item's.
    cards = [c for c in soup.select("div.card")
             if not (t := c.select_one(".card-title")) or t.get_text(strip=True) == name]
    variants: dict[str, list[str]] = {}
    for card in cards:
        spans = card.select("span[data-modifier-id]")
        if not spans:
            continue
        header = card_header(card) or "Normal"
        if header in variants:
            continue
        variants[header] = [ln for s in spans for ln in text_lines(s)]

    # Implicit lines (above the rule, e.g. "+1777 Gear Armor") stay on corrosion. Every other line has exactly
    # one corroded counterpart; tlidb gives both the same modifier id apart from the last digit (1 normal,
    # 0 corroded), so they are paired by id // 10. Multi-line effects are joined with " | ".
    # Gear stats sit in the "attrs2" block; a jewellery or belt base's own line ("+24 Intelligence" on Immolating
    # World, "+110 Max Life" on Omni-Elixir Notes) in the next block, so every line outside the affix list counts.
    implicit: list[str] = []
    paired: dict[int, dict] = {}
    for card in cards:
        header = card_header(card) or "Normal"
        if header not in ("Normal", "Corroded"):
            continue
        if header == "Normal" and not implicit:
            implicit = [" | ".join(text_lines(s)) for s in card.select("span[data-modifier-id]")
                        if not s.find_parent(class_="tierParent")]
        for s in card.select(".tierParent span[data-modifier-id]"):
            mod_id = int(s["data-modifier-id"])
            entry = paired.setdefault(mod_id // 10, {"id": mod_id // 10})
            entry["corroded" if header == "Corroded" else "text"] = " | ".join(text_lines(s))
    lines = [e for e in paired.values() if "text" in e]
    # Where each random line ("<A Random Blessing Buff Affix>") sits among the fixed lines on the Normal card: the
    # number of fixed lines above it (first on Lone Walker's Boots, last on Immolating World), as the game orders them.
    random_at: dict[str, int] = {}
    # Every random line in the card's order, a repeated one each time (Pantheon's Elegy: the Six Gods Dirge, then two
    # Six Gods and Lesser Deities Dirges; owner, 2026-11-11). Written when the item has more than one.
    random_order: list[str] = []
    for card in cards:
        if (card_header(card) or "Normal") != "Normal":
            continue
        above = 0
        for el in card.descendants:
            if isinstance(el, NavigableString):
                text = el.strip()
                if (text.startswith("<") and text.endswith(">") and text in variants
                        and not el.find_parent("span", attrs={"data-modifier-id": True})):
                    random_at.setdefault(text, above)
                    random_order.append(text)
            elif (el.name == "span" and el.has_attr("data-modifier-id") and el.find_parent(class_="tierParent")
                  and not el.find_parent("span", attrs={"data-modifier-id": True})):
                above += 1
        break
    # "Gains the following buffs by turns ...:" and the three buffs under it are one affix (owner, 2026-11-06).
    for group, options in variants.items():
        for i, line in enumerate(options):
            if group.startswith("<") and line.startswith("Gains the following buffs by turns"):
                options[i:i + 4] = [" ".join(options[i:i + 4])]
    entry = {"slug": slug, "name": name, "variants": variants,
             "implicit": implicit, "lines": lines}
    if random_at:
        entry["random_at"] = random_at
    if len(random_order) > 1:
        entry["random_order"] = random_order
    pick_one_pair(entry)
    return entry


# Legendaries whose fixed lines tlidb lists are really alternatives: the item rolls one pair of them, with its own
# implicit (owner, 2026-11-09: an Unholy Prayer has one Blessing's two lines; his Focus one has +4% Cold Resistance,
# tlidb's Agility one +4% Lightning). slug -> (group, [(pair word, implicit)]). ASSUMED: Tenacity's is Fire. An Oathkeeper
# has one element's "Adds X - Y <type> Damage to the gear" (owner, 2026-11-24; the game log's two have one each): no
# implicit (None), so the base's lines and the other lines stay.
PICK_ONE_PAIRS = {
    "Unholy_Prayer": ("<Random Blessing>", [("Agility", "+4% Lightning Resistance"), ("Focus", "+4% Cold Resistance"),
                                           ("Tenacity", "+4% Fire Resistance")]),
    "Oathkeeper": ("<Random Elemental Damage>", [("Fire", None), ("Cold", None), ("Lightning", None)]),
}


def pick_one_pair(entry: dict) -> None:
    """Turns the alternative pairs of a PICK_ONE_PAIRS legendary into one random line (a choice of three)."""
    rule = PICK_ONE_PAIRS.get(entry["slug"])
    if not rule:
        return
    group, pairs = rule
    normal, corroded, ids = [], [], []
    for word, implicit in pairs:
        mine = [l for l in entry["lines"] if f" {word} " in l["text"]]
        own = [implicit] if implicit else []
        normal.append(" | ".join(own + [l["text"] for l in mine]))
        corroded.append(" | ".join(own + [l.get("corroded", l["text"]) for l in mine]))
        ids.append([l["id"] for l in mine])
    entry["variants"][group] = normal
    entry["variants"][group + " Corroded"] = corroded
    if any(implicit for _, implicit in pairs):
        entry["implicit"] = []
    entry["lines"] = [l for l in entry["lines"] if not any(l["id"] in pair for pair in ids)]
    entry["random_at"] = {group: 0}
    entry["pair_ids"] = {group: ids}   # the game log names the pair by its lines' ids (app/GameLog.cpp)


def cmd_bulk(f: Fetcher, kind: str, dry_run: bool) -> None:
    """Every entry of the skill indexes ("skills") or the Legendary Gear index ("legendaries")."""
    indexes = SKILL_INDEXES if kind == "skills" else ["Legendary_Gear"]
    slugs: list[str] = []
    for idx in indexes:
        found = index_links(f.get(idx))
        print(f"{idx}: {len(found)} entries")
        slugs.extend(found)
    slugs = list(dict.fromkeys(slugs))
    print(f"total unique: {len(slugs)} (about {len(slugs) * f.delay / 60:.0f} min uncached)")
    if dry_run:
        return

    out_name = "skills.json" if kind == "skills" else "legendaries.json"
    path = JSON_DIR / out_name
    existing = json.loads(path.read_text(encoding="utf-8")) if path.exists() and kind == "skills" else {}
    results, failures = dict(existing), []
    for i, slug in enumerate(slugs, 1):
        if i % 25 == 0:
            print(f"[{i}/{len(slugs)}] {slug}", flush=True)
        try:
            html = f.get(slug)
            entry = parse_skill(slug, html) if kind == "skills" else parse_legendary(slug, html)
            results[entry["name"]] = entry
        except Exception as e:  # keep going; report at the end
            failures.append({"slug": slug, "error": str(e)})
    write_json(out_name, results)
    write_json(out_name.replace(".json", "_failures.json"), failures)


# The 38 craftable gear types, as named in the Source column of tlidb's Craft page.
GEAR_TYPES = [
    "Claw", "Dagger", "One-Handed Sword", "One-Handed Hammer", "One-Handed Axe", "Two-Handed Sword",
    "Two-Handed Hammer", "Two-Handed Axe", "Wand", "Rod", "Scepter", "Cane", "Tin Staff", "Cudgel", "Pistol", "Bow",
    "Crossbow", "Musket", "Fire Cannon", "STR Helmet", "DEX Helmet", "INT Helmet", "STR Chest Armor",
    "DEX Chest Armor", "INT Chest Armor", "STR Gloves", "DEX Gloves", "INT Gloves", "STR Boots", "DEX Boots",
    "INT Boots", "STR Shield", "DEX Shield", "INT Shield", "Necklace", "Ring", "Spirit Ring", "Belt",
]


def _modifier_text(span: Tag) -> str:
    """In-game text of a modifier span: tier markers dropped, <br> as ' | ' for multi-line effects."""
    for tier in span.select("span.tier"):
        tier.decompose()
    return " | ".join(text_lines(span))


def parse_gear_type(name: str, html: str) -> dict:
    """A gear type page (e.g. STR_Helmet): its base items and its craft affix pools.

    Prefix/suffix rows come from the "<Type> Craft" tab: tier ("0+", "0".."8"), required item level, weight and
    library (Basic/Advanced/Ultimate Affix). Rows of one affix share a family id (modifier id without the tier).
    """
    out = {"name": name, "bases": [], "prefixes": [], "suffixes": [], "base_affixes": [], "corrosion_base": []}
    # Tabs are <div id="STRHelmet" class="tab-pane ...">; the base items are in the tab named after the type
    # (Belt's first tab is Blending Rituals instead).
    parts = re.split(r'<div id="([^"]+)" class="tab-pane', html)
    panes = parts[0::2]
    tabs = dict(zip(parts[1::2], parts[2::2]))
    key = re.sub(r"[^a-z0-9]", "", name.lower())
    base_pane = next((p for tab, p in tabs.items() if re.sub(r"[^a-z0-9]", "", tab.lower()) == key),
                     panes[1] if len(panes) > 1 else html)
    soup = BeautifulSoup(base_pane, "html.parser")
    for card in soup.select("div.flex-grow-1"):
        link = card.find("a", href=True)
        if not link:
            continue
        divs = card.find_all("div", recursive=False)
        level = re.search(r"Require lv (\d+)", card.get_text(" ", strip=True))
        out["bases"].append({
            "name": link.get_text(strip=True),
            "slug": link["href"],
            "level": int(level.group(1)) if level else 1,
            "lines": [_modifier_text(s) for s in card.select("span[data-modifier-id]")],
            "category": divs[-1].get_text(strip=True) if divs else "",
        })

    # Legendaries of this gear type (their lines are what organs carry onto Vorax limbs), and for Vorax limbs
    # the organ slots they accept: "Graftable: Organs with Gloves、Chest Armor affixes".
    out["legendaries"] = list(dict.fromkeys(
        slug for slug, _ in re.findall(r'href="([^"]+)">([^<]+)</a>', tabs.get("LegendaryGear", ""))))
    graft = re.search(r"Graftable: Organs with (.*?) affixes", html)
    if graft:
        out["graftable"] = [g.strip() for g in re.split(r"[、,]", graft.group(1)) if g.strip()]

    craft = next((p for p in panes if "Craft</h1>" in p), "")
    pre, _, rest = craft.partition("Suffix")
    suf, _, tail = rest.partition('card-title">Base Affix')
    row_re = re.compile(r'<tr data-tier="([^"]+)"><td>[^<]*<td>(<span data-modifier-id="(\d+)">.*?</span>)\s*'
                        r'<td>(\d+)<td>(\d+)<td>([^<\n]+)', re.S)
    for part, key in ((pre, "prefixes"), (suf, "suffixes")):
        for tier, span_html, mod_id, lvl, weight, library in row_re.findall(part):
            span = BeautifulSoup(span_html, "html.parser").span
            out[key].append({
                "family": int(mod_id) // 100,
                "tier": tier,
                "text": _modifier_text(span),
                "level": int(lvl),
                "weight": int(weight),
                "library": library.strip().replace(" Affix", ""),
            })
    # Base and Corrosion Base affixes, each with its tier (the "tier tier1" mark before its text; the item card's
    # diamond colour), in "<key>_tiers" beside the texts.
    base_html, _, corrosion_html = tail.partition('card-title">Corrosion Base')
    for part, key in ((base_html, "base_affixes"), (corrosion_html, "corrosion_base")):
        out[key + "_tiers"] = []
        for span in BeautifulSoup(part, "html.parser").select("span[data-modifier-id]"):
            mark = span.select_one("span.tier")   # read before _modifier_text, which drops it
            tier = next((c[4:] for c in (mark.get("class", []) if mark else []) if re.fullmatch(r"tier\d+", c)), "")
            out[key].append(_modifier_text(span))
            out[key + "_tiers"].append(int(tier) if tier else None)
    return out


VORAX_TYPES = [
    "Vorax Limb: Head", "Vorax Limb: Chest", "Vorax Limb: Hands", "Vorax Limb: Legs", "Vorax Aberrant Limb: Legs",
    "Vorax Limb: Neck", "Vorax Limb: Digits", "Vorax Aberrant Limb: Digits", "Vorax Limb: Waist",
    "Vorax Aberrant Limb: Waist",
]


def _cell(row: dict, col: str) -> str:
    cell = row.get(col) or {}
    return " | ".join(cell.get("text", []))


def parse_medium_tiers(html: str) -> list[dict]:
    """Activation Medium "Progression" table: [{"tier": "3", "lines": [...]}, ...], best tier last."""
    i = html.find("Progression /")
    if i < 0:
        return []
    table = html[i:html.find("</table>", i)]
    tiers = []
    for tier, cell in re.findall(r"<tr><td>(\d+)</td><td>(.*?)</td></tr>", table, re.S):
        soup = BeautifulSoup(cell, "html.parser")
        tiers.append({"tier": tier, "lines": [_modifier_text(s) for s in soup.select("span[data-modifier-id]")]})
    return tiers


def parse_pactspirit(slug: str, html: str) -> dict:
    """A Pactspirit page: type and rarity, the major node's lines per level ("Upgrade Reward" table), and the
    branch nodes (name, lines, ring: Inner / Mid / Outer / Destiny, tlidb order)."""
    soup = BeautifulSoup(html, "html.parser")
    h1 = soup.find("h1")
    name = h1.get_text(strip=True) if h1 else slug
    levels = {}
    table = re.search(r"Upgrade Reward</caption>(.*?)</table>", html, re.S)
    if table:
        for lv, cell in re.findall(r"<tr><td>(\d+)<td>(.*?)(?=<tr>|</tbody>|$)", table.group(1), re.S):
            cell_soup = BeautifulSoup(cell, "html.parser")
            lines = []
            for m in cell_soup.select("div.modifier"):
                lines += text_lines(m)
            levels[lv] = lines
    nodes = []
    for box in soup.select("div.flex-grow-1.ms-2"):
        ring = box.find(class_="ring")
        title = box.find("div")
        if not ring or not title:
            continue
        lines = []
        for m in box.select("div.modifier"):
            for s in m.select("small"):
                s.decompose()
            lines += text_lines(m)
        img = box.find_previous("img")
        nodes.append({"name": title.get_text(strip=True), "ring": ring.get_text(strip=True).replace(" effect", ""),
                      "lines": lines, "order": int(img["data-level"]) if img and img.has_attr("data-level") else 0})
    tags = [s.get_text(strip=True) for s in soup.select(".tag, .badge")][:4]
    return {"slug": slug, "name": name, "tags": tags, "levels": levels, "nodes": nodes}


def cmd_pactspirits(f: Fetcher) -> None:
    """All Pactspirits (from the Pactspirit index) and the Fate pool (Destiny page)."""
    index = f.get("Pactspirit")
    slugs = list(dict.fromkeys(re.findall(r'<a [^>]*href="([^"/#][^"]*)"[^>]*>[^<]+</a>\s*</div>\s*<div[^>]*>\s*<span', index)))
    if not slugs:   # fall back to every entry link next to a pactspirit icon
        slugs = list(dict.fromkeys(re.findall(r'pactspirit_smallicon.*?href="([^"/#][^"]*)"', index, re.S)))
    # Type and rarity from the index rows: "Name | Type | Rarity".
    rows = {}
    for m in re.finditer(r'href="([^"/#][^"]*)"[^>]*>([^<]+)</a>(.*?)(?=pactspirit_smallicon|$)', index, re.S):
        bits = [b for b in (s.strip() for s in re.sub(r"<[^>]+>", "|", m.group(3)).split("|")) if b]
        if len(bits) >= 2 and bits[1] in ("Magic", "Rare", "Legendary", "Epic", "Normal"):
            rows[m.group(1)] = {"type": bits[0], "rarity": bits[1]}
    data = {}
    for slug in rows:
        try:
            pact = parse_pactspirit(slug, f.get(slug))
        except Exception as e:  # keep going; report at the end
            print(f"  failed {slug}: {e}", file=sys.stderr)
            continue
        pact.update(rows[slug])
        data[pact["name"]] = pact
    print(f"  {len(data)} Pactspirits")
    write_json("pactspirits.json", data)

    # Fates (Destiny page cards): name, lines, and what they replace ("Install to replace a Micro Talent
    # Node" -> micro; Medium -> medium; Undetermined Fate Slot -> undetermined).
    fates = []
    soup = BeautifulSoup(f.get("Destiny"), "html.parser")
    for card in soup.select("div.flex-grow-1"):
        link = card.find("a", href=True)
        if not link:
            continue
        text = card.get_text(" ", strip=True)
        slot = ("micro" if "Micro Talent Node" in text else "medium" if "Medium Talent Node" in text
                else "undetermined" if "Undetermined Fate" in text else "")
        if not slot:
            continue
        name = link.get_text(strip=True)
        kind = name.split(":")[0].strip() if ":" in name else name
        # The card's frame colour, as the game's tooltip: tlidb's ui_item_quality on the picture beside it.
        icon = card.parent.find("img", class_=re.compile(r"ui_item_quality\d+")) if card.parent else None
        quality = re.search(r"ui_item_quality(\d+)", " ".join(icon.get("class", []))) if icon else None
        rarity = {"2": "Magic", "3": "Rare", "100": "Legendary", "110": "Ultimate"}.get(quality.group(1) if quality else "", "")
        fates.append({"name": name, "kind": kind, "slot": slot, "rarity": rarity,
                      "lines": [_modifier_text(s) for s in card.select("span[data-modifier-id]")]})
    print(f"  {len(fates)} Fates")
    write_json("fates.json", fates)


def cmd_slates(f: Fetcher) -> None:
    """Non-legendary Divinity Slate talent pools from tlidb's Craft page, per god or profession:
    [{"text", "kind": core|micro|medium|legendary|other}]. "[Micro Talent] +9% damage" keeps only the
    effect text ("+9% damage"); core talents keep their name. Nether King and New God slates have their
    own rules (owner) and are listed but flagged "unique"."""
    pools: dict[str, list] = {}
    for table in parse_tables(f.get("Craft")):
        if not table["rows"] or _cell(table["rows"][0], "Source") != "Non-Legendary Divinity Slate":
            continue
        for r in table["rows"]:
            god = _cell(r, "Type") or "Other"
            text = _cell(r, "Affix Effect")
            if "Source:Hero Trait" in text:   # Prophecy of Revelation's talents: board nodes, not slates (owner)
                continue
            m = re.match(r"\[([^\]]+)\]\s*(.*)$", text, re.S)
            label, effect = (m.group(1), m.group(2)) if m else ("", text)
            kind = {"Micro Talent": "micro", "Medium Talent": "medium",
                    "Legendary Medium Talent": "legendary"}.get(label, "core" if label else "other")
            entry = {"text": effect, "kind": kind}
            if kind == "core":
                entry["name"] = label
            pools.setdefault(god, [])
            if entry not in pools[god]:
                pools[god].append(entry)
    # Nether King nodes: Fixed or Brand ("socket"). tlidb's Nether King's Divinity page lists them by talent id;
    # the 900002xx Ultimates are the Fixed Talent Nodes and the 92xxxxxx Ultimates the Brand Talent Node pool
    # (ASSUMED from the id ranges; matches the owner's examples: the +5% Judgment multiplier is Fixed only,
    # the +10% ones Brand only). Micro, Medium and Legendary Medium nodes are Brands.
    def squash(s: str) -> str:
        s = re.sub(r"\((Max [^)]*)\)|\[[^\]]*\]", "", s)   # the Craft page adds "(Max Active Divinity: 1)"
        return re.sub(r"\s+", "", s.replace("|", ""))
    sockets: dict[str, str] = {}
    page = BeautifulSoup(f.get("Nether_Kings_Divinity"), "html.parser").select_one("#NetherKing")
    for node in page.select(".talent-node-name[data-talent-id]") if page else []:
        card = node.find_parent(class_="flex-grow-1")
        text = "".join(x.get_text("", strip=True) for x in card.select("[data-source]"))
        talent = int(node["data-talent-id"])
        sockets[squash(text)] = "fixed" if 90000200 <= talent < 90000300 else "brand"
    for entry in pools.get("Nether King", []):
        socket = sockets.get(squash(entry["text"]))
        if socket is None:
            raise SystemExit(f"Nether King node not on the Nether King's Divinity page: {entry['text']!r}")
        entry["socket"] = socket
    # Banishment (a Nether King's Divinity) drops with one of these effects (owner); their text is in the
    # hover cards of the "Effect: X" links on its page, one line per <br>.
    banishment: dict[str, list[str]] = {}
    soup = BeautifulSoup(f.get("Nether_Kings_Divinity_Banishment"), "html.parser")
    for link in soup.select("[data-hover]"):
        label = link.get_text(" ", strip=True)
        if not label.startswith("Effect: ") or label[8:] in banishment:
            continue
        card = BeautifulSoup(f.get(link["data-hover"]), "html.parser").select_one(".card-text")
        banishment[label[8:]] = text_lines(card) if card else []
    data = {"unique": ["Nether King", "New God"], "pools": pools, "banishment_effects": banishment}
    print(f"  {len(pools)} pools: " + ", ".join(f"{g} {len(v)}" for g, v in sorted(pools.items())))
    print(f"  {len(banishment)} Banishment effects: " + ", ".join(banishment))
    write_json("slates.json", data)


def cmd_prisms(f: Fetcher) -> None:
    """Ethereal Prism pools from tlidb's Craft page (owner's slot rules):
    base affixes (an addition to the page's core talent, a replacement core talent, or the +75% random
    affix effect), slot 1 areas, slot 2 "within the area" effects (Rare gauges), slot 3 legendary effects
    (Legendary gauges and core talent mutations). Replacement core talents' effects come from the
    "[Name] ..." text of the mutation rows."""
    rows = []
    for table in parse_tables(f.get("Craft")):
        if table["rows"] and _cell(table["rows"][0], "Source") == "Ethereal Prism":
            rows = [{"text": _cell(r, "Affix Effect"), "type": _cell(r, "Type")} for r in table["rows"]]
    seen = set()
    data = {"base": [], "area": [], "slot2": [], "slot3": [], "replacements": {}}
    for r in rows:
        text, kind = r["text"], r["type"]
        if (text, kind) in seen:
            continue
        seen.add((text, kind))
        parts = [s.strip() for s in text.split(" | ")]
        if kind == "Base Affix":
            if parts[0].startswith("Replaces the Core Talent"):
                name = parts[0].rsplit(" with ", 1)[-1].strip()
                data["base"].append({"text": text, "kind": "replacement", "core": name})
            elif parts[0].startswith("Adds an additional effect to the Core Talent"):
                data["base"].append({"text": text, "kind": "addition", "lines": parts[1:]})
            else:
                data["base"].append({"text": text, "kind": "amplify"})
        elif kind == "Random Affix":
            area = re.match(r"The area of effect expands to (\d+)x(\d+) Rectangle", parts[0])
            if area:
                data["area"].append(f"{area.group(1)}x{area.group(2)}")
            elif "Mutated Core Talents" in text:
                data["slot3"].append({"text": text, "kind": "mutation"})
                m = re.search(r"\[([^\]]+)\]\s*(.*)$", text)
                if m:
                    lines = [s.strip() for s in m.group(2).split(" | ") if s.strip()]
                    data["replacements"].setdefault(m.group(1), lines)
        elif kind == "Prism Gauge - Rare":
            data["slot2"].append(text)
        elif kind == "Prism Gauge - Legendary":
            data["slot3"].append({"text": text, "kind": "legendary"})
    # Replacement cores with no mutation row: their own page lists the effect between the name and
    # the "Ethereal Prism: <name>" item title.
    for base in data["base"]:
        name = base.get("core")
        if base["kind"] != "replacement" or name in data["replacements"]:
            continue
        page = BeautifulSoup(f.get(name.replace(" ", "_").replace("'", "")), "html.parser")
        lines = [ln for ln in text_lines(page.find(class_="page-content") or page) if ln]
        try:
            start = lines.index(name) + 1
            end = next(i for i in range(start, len(lines)) if lines[i].startswith("Ethereal Prism"))
            data["replacements"][name] = [ln for ln in lines[start:end] if ln != name]
        except (ValueError, StopIteration):
            print(f"  no effect text found for replacement core {name}", file=sys.stderr)
    data["area"] = sorted(set(data["area"]), key=lambda a: [int(x) for x in a.split("x")])
    print(f"  {len(data['base'])} base, {len(data['area'])} areas, {len(data['slot2'])} slot 2, "
          f"{len(data['slot3'])} slot 3, {len(data['replacements'])} replacement cores")
    write_json("prisms.json", data)


def cmd_mediums(f: Fetcher) -> None:
    """Adds tier tables to the Activation Medium supports in skills.json. They have no level table: each
    tier has a trigger and bonus lines, and most let the player pick a Cooldown Recovery Speed or a
    Duration bonus ("bonus_choice")."""
    path = JSON_DIR / "skills.json"
    skills = json.loads(path.read_text(encoding="utf-8"))
    for name, card in skills.items():
        if "Activation Medium" not in card.get("tags", []):
            continue
        card["tiers"] = parse_medium_tiers(f.get(card["slug"]))
        text = " ".join(line for block in card.get("description", []) for line in block)
        card["bonus_choice"] = "<Cooldown Recovery Speed or Duration Bonus>" in text
        print(f"  {name}: {len(card['tiers'])} tiers{', bonus choice' if card['bonus_choice'] else ''}")
    write_json("skills.json", skills)


def cmd_canvas(f: Fetcher) -> None:
    """Adds tier tables (T2, T1, T0) to the Divinity Canvas supports (Noble, Magnificent) in skills.json: the
    card text shows one tier's roll (T1 on the pages checked), the "Progression" table every tier's rolled lines."""
    path = JSON_DIR / "skills.json"
    skills = json.loads(path.read_text(encoding="utf-8"))
    for name, card in skills.items():
        if not (name.endswith("(Noble)") or name.endswith("(Magnificent)")):
            continue
        try:
            card["tiers"] = parse_medium_tiers(f.get(card["slug"]))
        except (RuntimeError, requests.RequestException) as e:
            print(f"  ? {name}: {e}", file=sys.stderr)
            continue
        print(f"  {name}: {len(card['tiers'])} tiers", flush=True)
    write_json("skills.json", skills)


def cmd_crafting(f: Fetcher) -> None:
    """Crafting pools beyond the gear types: Hero Memories (with tiers), Blending Rituals (belts), TOWER
    Sequence (weapons) and Memory Revival affixes, from tlidb's Craft and Hero Memories pages. tlidb's Soul Candle
    affixes are left out: Soul Candles are no longer in the game (owner, 2026-10-29)."""
    craft = parse_tables(f.get("Craft"))
    by_type = lambda table: [{"text": _cell(r, "Affix Effect"), "source": _cell(r, "Source"), "type": _cell(r, "Type")}
                             for r in table["rows"]]
    find = lambda source: next(t for t in craft if t["rows"] and _cell(t["rows"][0], "Source").startswith(source))

    memories = {}
    for table in parse_tables(f.get("Hero_Memories")):
        kind = table["header"].split(" /")[0]
        if kind not in ("Base Stats", "Fixed Affix", "Random Affix"):
            continue
        for r in table["rows"]:
            memories.setdefault(_cell(r, "Source"), {}).setdefault(kind, []).append({
                "tier": _cell(r, "Tier"), "text": _cell(r, "Modifier"),
                "level": int(_cell(r, "Level") or 0), "weight": int(_cell(r, "Weight") or 0)})

    tower = []
    for r in find("Claw, Cane")["rows"]:
        tower.append({"text": _cell(r, "Affix Effect"), "sequence": _cell(r, "Type"),
                      "gear": [g.strip() for g in _cell(r, "Source").split(",")]})
    data = {
        "hero_memories": memories,
        "blending": [r["text"] for r in by_type(find("Belt")) if r["type"] == "Blending Rituals"],
        "tower_sequence": tower,
        "memory_revival": by_type(find("Memory Revival")),
    }
    write_json("crafting.json", data)


def _modifier_texts(html: str) -> dict[str, str]:
    """Every "data-modifier-id" on a page -> its line text, ranges kept ("+(55–65)% Tangle Damage Enhancement")."""
    out: dict[str, str] = {}
    for span in BeautifulSoup(html, "html.parser").select("[data-modifier-id]"):
        text = " ".join(span.get_text(" ", strip=True).split())
        out.setdefault(span["data-modifier-id"], text.replace(" %", "%").replace("( ", "(").replace(" )", ")"))
    return out


def cmd_ids(f: Fetcher) -> None:
    """The game's own ids, for reading characters from the game log (UE_game.log): each gear base's and legendary's
    id from its page ("id: 2019"), a legendary's line ids, and the gear type pages' affix ids. -> item_ids.json."""
    gear = json.loads((JSON_DIR / "gear_types.json").read_text(encoding="utf-8"))
    legendaries = list(json.loads((JSON_DIR / "legendaries.json").read_text(encoding="utf-8")).values())
    out: dict = {"bases": {}, "legendaries": {}, "affixes": {}}
    for name in list(GEAR_TYPES) + list(VORAX_TYPES):
        slug = name.replace(": ", "_").replace(" ", "_")
        out["affixes"].update(_modifier_texts(f.get(slug)))
    # The Craft page: corrosion mutations ("Has Hasten"), blending lines, and the Vorax Limb bases' ids
    # ("ItemBase%2F380004" -> Vorax_Limb_Chest -> "Vorax Limb: Chest").
    craft = f.get("Craft")
    out["affixes"].update(_modifier_texts(craft))
    vorax_by_slug = {n.replace(": ", "_").replace(" ", "_"): n for n in VORAX_TYPES}
    for base_id, slug in re.findall(r'ItemBase%2F(\d+)" href="([^"]+)"', craft):
        if slug in vorax_by_slug:
            out["bases"][base_id] = {"type": vorax_by_slug[slug], "name": vorax_by_slug[slug], "vorax": True}
    # Hero Memory, Ethereal Prism, Fate and Divinity Slate affix ids, one table each.
    for key, slug in (("memories", "Hero_Memories"), ("prisms", "Ethereal_Prism"), ("fates", "Destiny"),
                      ("divinity", "Divinity_Slate")):
        out[key] = _modifier_texts(f.get(slug))
    # Nether King slate talents: talent cards ("data-talent-id") rather than modifier ids; a card's lines joined " | ".
    out["slate_talents"] = {}
    for slug in ("Nether_Kings_Divinity",):
        for span in BeautifulSoup(f.get(slug), "html.parser").select("[data-talent-id]"):
            card = span.find_parent(class_="flex-grow-1")
            body = card.select_one("[data-source]") if card else None
            if not body:
                continue
            for br in body.find_all("br"):
                br.replace_with(" | ")
            text = " ".join(body.get_text(" ", strip=True).split()).replace(" %", "%").replace("( ", "(").replace(" )", ")")
            out["slate_talents"].setdefault(span["data-talent-id"], text)
    todo = [(t, b) for t, g in gear.items() for b in g["bases"]]
    for i, (type_name, b) in enumerate(todo, 1):
        try:
            html = f.get(b["slug"])
        except (RuntimeError, requests.RequestException) as e:
            print(f"  ? {b['slug']}: {e}", file=sys.stderr)
            continue
        m = re.search(r"id: (\d+)", html)
        if m:
            out["bases"][m.group(1)] = {"type": type_name, "name": b["name"]}
        if i % 25 == 0:
            print(f"  bases {i}/{len(todo)}", flush=True)
    for i, leg in enumerate(legendaries, 1):
        try:
            html = f.get(leg["slug"])
        except (RuntimeError, requests.RequestException) as e:
            print(f"  ? {leg['slug']}: {e}", file=sys.stderr)
            continue
        m = re.search(r"id: (\d+)", html)
        base = re.search(r"ItemBase%2F(\d+)", html)
        if m:
            out["legendaries"][m.group(1)] = {"name": leg["name"], "base": base.group(1) if base else None,
                                              "lines": _modifier_texts(html)}
        if i % 25 == 0:
            print(f"  legendaries {i}/{len(legendaries)}", flush=True)
    write_json("item_ids.json", out)
    print(f"  {len(out['bases'])} bases, {len(out['legendaries'])} legendaries, {len(out['affixes'])} affixes")


def _add_unlisted_legendaries(f: Fetcher, data: dict) -> None:
    """Legendaries on a base that only drops as that legendary (Omniscient Prototype on Divine Body, an INT Chest
    Armor from the Netherrealm Trait Card [Tolerant]) are missing from their gear type page's Legendary Gear tab:
    each one's type is read from its base's page ("Base: Divine Body" -> "INT Chest Armor")."""
    path = JSON_DIR / "legendaries.json"
    if not path.exists():
        return
    listed = {slug for g in data.values() for slug in g.get("legendaries", [])}
    for leg in json.loads(path.read_text(encoding="utf-8")).values():
        if leg["slug"] in listed or not leg.get("variants"):   # slates and other gear-less entries have no variants
            continue
        base = re.search(r'data-hover="\?s=ItemBase%2F\d+" href="([^"]+)"', f.get(leg["slug"]))
        text = BeautifulSoup(f.get(base.group(1)), "html.parser").get_text("\n", strip=True) if base else ""
        type_name = next((n for n in data if re.search(rf"^{re.escape(n)}$", text, re.M)), None)
        if type_name:
            data[type_name]["legendaries"].append(leg["slug"])
            print(f"  {leg['name']}: on {base.group(1)}, a {type_name} (not on the type page)")
        else:
            print(f"  ? {leg['name']}: no gear type found", file=sys.stderr)


def cmd_gear(f: Fetcher) -> None:
    # Matchless legendaries (tlidb's Matchless Legendary gear page): First Aember's Desecration turns it into a random
    # pair of Matchless Legendary Gloves (the Crafter's "Made from First Aember").
    matchless = set(re.findall(r'href="([^"/#?]+)"', f.get("Matchless_Legendary_gear")))
    data = {}
    for name in GEAR_TYPES:
        g = parse_gear_type(name, f.get(name.replace(" ", "_")))
        g["matchless"] = [slug for slug in g.get("legendaries", []) if slug in matchless]
        print(f"  {name}: {len(g['bases'])} bases, {len(g['prefixes'])} prefix rows, {len(g['suffixes'])} suffix rows, "
              f"{len(g['base_affixes'])} base affixes, {len(g['corrosion_base'])} corrosion")
        data[name] = g
    _add_unlisted_legendaries(f, data)
    write_json("gear_types.json", data)
    vorax = {}
    for name in VORAX_TYPES:
        g = parse_gear_type(name, f.get(name.replace(": ", "_").replace(" ", "_")))
        print(f"  {name}: {len(g['prefixes'])} prefix rows, {len(g['suffixes'])} suffix rows, {len(g['base_affixes'])} base affixes")
        vorax[name] = g
    write_json("vorax.json", vorax)


def cmd_boards(f: Fetcher) -> None:
    # The Talent page's "Profession" tab lists every god/goddess panel as a card list.
    soup = BeautifulSoup(f.get("Talent"), "html.parser")
    pane = soup.select_one("div#Profession")
    slugs = list(dict.fromkeys(
        a["href"] for a in (pane.select("div.flex-grow-1 > a[href]") if pane else [])
        if _is_entry_link(a["href"])
    ))
    print(f"Talent: {len(slugs)} boards")
    boards, failures = [], []
    for i, slug in enumerate(slugs, 1):
        print(f"[{i}/{len(slugs)}] {slug}")
        try:
            boards.append(parse_talent_board(slug, f.get(slug)))
        except Exception as e:
            failures.append({"slug": slug, "error": str(e)})
    write_json("talent_boards.json", boards)
    if failures:
        write_json("talent_boards_failures.json", failures)


def cmd_followers(f: Fetcher) -> None:
    """Follower Recommendation Letters: one entry per letter card (type, rarity, own lines, innate skill pool,
    Active Skill Slot count)."""
    slugs = sorted(set(re.findall(r'href="(Recommendation_Letter[^"]*)"', f.get("Follower"))))
    letters = []
    for slug in slugs:
        soup = BeautifulSoup(f.get(slug), "html.parser")
        for card in soup.select("div.card.ui_item"):
            header = card.select_one("div.card-header")
            body = card.select_one("div.card-body")
            if not header or not body:
                continue
            tags = [t.get_text(strip=True) for t in body.select("span.tag")]
            if len(tags) < 2:   # the page's Drop Source / Info cards
                continue
            lines_div = body.select_one("div.mt-2")
            lines = []
            if lines_div:
                for chunk in lines_div.decode_contents().split("<br/>"):
                    text = re.sub(r"\s+", " ", BeautifulSoup(chunk, "html.parser").get_text(" ", strip=True)).strip()
                    text = re.sub(r"^\[\s*[^\]]*\]\s*", "", text)   # "[Rampaging Rat] +2 ..." -> "+2 ..."
                    if text:
                        lines.append(text)
            slot_text = body.find(string=re.compile("Active Skill Slot"))
            slots = 0
            if slot_text:
                m = re.search(r":\s*(\d+)", slot_text.find_parent("div").get_text(" ", strip=True))
                slots = int(m.group(1)) if m else 0
            letters.append({"letter": slug.replace("_", " "), "title": header.get_text(" ", strip=True),
                            "rarity": tags[0] if tags else "", "type": tags[1] if len(tags) > 1 else "",
                            "lines": lines, "skills": [a.get_text(strip=True) for a in body.select("ul li a")],
                            "slots": slots})
    print(f"  {len(letters)} follower letters")
    write_json("followers.json", letters)

    # Each Tartarus / Origin Tartarus skill page ends with two mod cards (owner): "Drop" lists the random
    # supports a drop can come with; the next card ("Empty Support Skill Slot") lists the mods an equipped
    # skill can be tempered with, which never drop. The raw HTML is split at the card headers because the
    # page leaves tags open and the parser would nest the second card inside the first.
    skills = json.loads((JSON_DIR / "skills.json").read_text(encoding="utf-8"))

    def parse_mods(segment: str) -> list[dict]:
        mods = []
        for div in BeautifulSoup(segment, "html.parser").select("div.tierParent > div"):
            parts = div.decode_contents().split("<br/>")
            first = BeautifulSoup(parts[0], "html.parser").get_text(" ", strip=True)
            mod_name, _, rest = first.partition(":")
            lines = [rest] + [BeautifulSoup(x, "html.parser").get_text(" ", strip=True) for x in parts[1:]]
            lines = [re.sub(r"\s+", " ", x).strip() for x in lines]
            mod = {"name": re.sub(r"\s+", " ", mod_name).strip(), "lines": [x for x in lines if x]}
            # The game log's MercenarySkillDebug "Prefix" ids are these modifier ids.
            id_span = div.select_one("span[data-modifier-id]")
            if id_span and id_span["data-modifier-id"].isdigit():
                mod["id"] = int(id_span["data-modifier-id"])
            mods.append(mod)
        return mods

    pools = {}
    for name, card in skills.items():
        if not name.startswith(("Tartarus:", "Origin Tartarus:")):
            continue
        html = f.get(card["slug"])
        drop_at = html.find(">Drop</div>")
        temper_at = html.find("Func_Mercenary_EmptyAffix", drop_at)
        source_at = html.find("Drop Source", drop_at)
        if drop_at < 0:
            continue
        drop_end = temper_at if temper_at > 0 else source_at
        pools[name] = {"drop": parse_mods(html[drop_at:drop_end]),
                       "temper": parse_mods(html[temper_at:source_at]) if temper_at > 0 else []}
        # The page's Info card ("id: 3980011") is the skill's game id (the log's MercenarySkillDebug BaseId).
        game_id = re.search(r">\s*id:\s*(\d+)\s*<", html)
        if game_id:
            pools[name]["id"] = int(game_id.group(1))
    print(f"  {len(pools)} Tartarus skill pools")
    write_json("follower_mods.json", pools)


def cmd_modules(f: Fetcher) -> None:
    """The affixes a Synthetic Troop Module rolls ("<Random Module-Related Affix>"): Programs and Protocols on a
    Module, and also Aura Overwrites and Source Codes on an Ultimate Module. tlidb lists both pools on each Module's
    page; their text is in the links' hover cards, one line per <br>."""
    html = f.get("Module_Ratlin_Stormer_Captain")
    ultimate_at = html.find("Random Module-Related Ultimate Affix")
    soup = BeautifulSoup(html, "html.parser")
    affixes: dict[str, dict] = {}
    for link in soup.select("[data-hover]"):
        name = link.get_text(" ", strip=True)
        hover = BeautifulSoup(f.get(link["data-hover"]), "html.parser")
        card = hover.select_one(".card-text")
        if not card:   # a minion skill's link, not an affix
            continue
        title = hover.select_one(".card-title[data-id]")
        ultimate = ultimate_at >= 0 and html.find(str(link["data-hover"]), ultimate_at) >= 0 and             html.find(str(link["data-hover"])) > ultimate_at
        if name in affixes:
            continue
        affixes[name] = {"lines": text_lines(card), "ultimate_only": ultimate}
        # The game log names a Module's affixes by id: 772000000 + the hover card's data-id - 2000 (Haste Protocol's
        # 2018 is 772000018 and Resistance Protocol's 2021 is 772000021 in the owner's 2026-10-28 log). UNVERIFIED for
        # the Ultimate-only affixes.
        if title:
            affixes[name]["id"] = 772000000 + int(title["data-id"]) - 2000
    normal = sum(1 for a in affixes.values() if not a["ultimate_only"])
    print(f"  {len(affixes)} affixes, {normal} on any Module, {len(affixes) - normal} on Ultimate Modules only")
    write_json("module_affixes.json", affixes)


def parse_minion_table(html: str) -> dict | None:
    """A summon skill page's "Minion" tab: the minion's fixed stats ("Critical strike rating: 500") and its per-level
    table (skill_level, hp, damage, armour). None when the page has no such tab (the Modules)."""
    soup = BeautifulSoup(html, "html.parser")
    pane = soup.select_one("div#Minion")
    if pane is None:
        return None
    fixed: dict[str, float] = {}
    for span in pane.select("span.btn"):
        if m := re.fullmatch(r"([A-Za-z_ ]+):\s*(-?[\d.]+)", span.get_text(strip=True)):
            fixed[m.group(1).strip()] = float(m.group(2))
    levels = []
    for table in pane.find_all("table"):
        heads = [th.get_text(strip=True).lower() for th in table.select("thead th")]
        if not heads:   # tlidb puts the header row in the body
            first = table.find("tr")
            heads = [td.get_text(strip=True).lower() for td in first.find_all(["td", "th"])] if first else []
        if heads[:1] != ["skill_level"]:
            continue
        for tr in table.find_all("tr"):
            cells = [td.get_text(strip=True) for td in tr.find_all("td")]
            if len(cells) == len(heads) and cells[0].isdigit():
                levels.append({h: float(c) if "." in c else int(c) for h, c in zip(heads, cells)})
    for row in levels:
        row["level"] = row.pop("skill_level")
    return {"fixed": fixed, "levels": levels}


def cmd_minions(f: Fetcher) -> None:
    """Synthetic Troop minions: each troop skill's minion skills (its card's "Minion Skill:" links) and the minion
    stat table, and the Spirit Magus table. Only Summon Machine Guard, Spider Tank and Grim Phantom have a Minion tab on tlidb; the owner
    (2026-11-03, in game) found the Modules' troops scale the same, so one Synthetic Troop table serves all."""
    skills = json.loads((JSON_DIR / "skills.json").read_text(encoding="utf-8"))
    troops: dict[str, dict] = {}
    minion_skills: dict[str, dict] = {}
    tables: list[tuple[str, dict]] = []
    for name, card in skills.items():
        if card.get("category") != "active" or "Synthetic Troop" not in card.get("tags", []):
            continue
        html = f.get(card["slug"])
        block = re.search(r"Minion Skill:(.*?)</div>\s*</div>", html, re.S)
        links = re.findall(r'href="([^"#/?]+)"[^>]*>([^<]+)</a>', block.group(1)) if block else []
        troops[name] = {"minion_skills": [n.strip() for _, n in links]}
        for slug, n in links:
            if n.strip() not in minion_skills:
                s = parse_skill(slug, f.get(slug))
                minion_skills[s["name"]] = {k: s[k] for k in ("slug", "tags", "stats", "description", "id") if k in s}
                if s["levels"] and "added_damage_effectiveness" in s["levels"][0]:
                    minion_skills[s["name"]]["added_damage_effectiveness"] = s["levels"][0]["added_damage_effectiveness"]
        if table := parse_minion_table(html):
            tables.append((name, table))
    if not tables:
        raise RuntimeError("no Minion tab on any troop skill page")
    for other, table in tables[1:]:
        if table["levels"] != tables[0][1]["levels"]:
            print(f"  warning: {other}'s Minion table differs from {tables[0][0]}'s", file=sys.stderr)
    stats = tables[0][1]
    print(f"  {len(troops)} troop skills, {len(minion_skills)} minion skills, {len(stats['levels'])} table levels")
    # Spirit Magi have their own table (more Life); their skills are ordinary cards in skills.json.
    magi = [(n, parse_minion_table(f.get(c["slug"]))) for n, c in skills.items()
            if re.fullmatch(r"Summon \w+ Magus", n)]
    magi = [(n, t) for n, t in magi if t]
    if not magi:
        raise RuntimeError("no Minion tab on any Spirit Magus skill page")
    for other, table in magi[1:]:
        if table["levels"] != magi[0][1]["levels"]:
            print(f"  warning: {other}'s Minion table differs from {magi[0][0]}'s", file=sys.stderr)
    write_json("minions.json", {"synthetic_troop": stats, "spirit_magus": magi[0][1], "troops": troops, "skills": minion_skills})


def cmd_skilltypes(f: Fetcher) -> None:
    """Marks each skill in skills.json "active" or "passive" from tlidb's Active Skill and Passive Skill index
    pages (each row's own link; links inside a row, such as a Spirit Magus's minion skills, are not rows)."""
    path = JSON_DIR / "skills.json"
    skills = json.loads(path.read_text(encoding="utf-8"))
    by_slug = {card["slug"]: name for name, card in skills.items()}
    for page, category in (("Active_Skill", "active"), ("Passive_Skill", "passive")):
        for slug in re.findall(r'class="flex-grow-1[^"]*"><a [^>]*href="([^"/#?]+)"', f.get(page)):
            if slug in by_slug:
                skills[by_slug[slug]]["category"] = category
    # Synthetic Troop Modules are on neither index page; in game they sit in an active skill slot (the game log puts
    # them there; alpha feedback 2026-11-01: a Module could not be picked).
    for card in skills.values():
        if not card.get("category") and card.get("name", "").startswith("Module:") and "Synthetic Troop" in card.get("tags", []):
            card["category"] = "active"
    counts = {c: sum(1 for card in skills.values() if card.get("category") == c) for c in ("active", "passive")}
    print(f"  {counts['active']} active, {counts['passive']} passive")
    write_json("skills.json", skills)


ICON_DIR = REPO_ROOT / "data" / "icons"
ICON_INDEXES = ("Active_Skill", "Support_Skill", "Passive_Skill", "Activation_Medium_Skill",
                "Magnificent_Support_Skill", "Noble_Support_Skill", "Modularization_Skill")   # Modules and their supports


def cmd_icons(f: Fetcher, size: int) -> None:
    """Skill icons from tlidb's skill index pages (each row's icon next to its link), saved as
    data/icons/<slug>.png at `size` px. They are the game's art: kept out of git (.gitignore)."""
    from io import BytesIO
    from PIL import Image

    ICON_DIR.mkdir(parents=True, exist_ok=True)
    wanted: dict[str, str] = {}
    for page in ICON_INDEXES:
        for url, slug in re.findall(r'<img[^>]+src="(https://cdn\.tlidb\.com/[^"]+/Icon/[^"]+)"[\s\S]{0,400}?href="([^"/#?]+)"',
                                    f.get(page)):
            wanted.setdefault(slug, url)
    have = 0
    for slug, url in sorted(wanted.items()):
        out = ICON_DIR / f"{slug}.png"
        if out.exists() and not f.refresh:
            have += 1
            continue
        wait = f.delay - (time.monotonic() - f._last)
        if wait > 0:
            time.sleep(wait)
        f._last = time.monotonic()
        resp = f._session.get(url, timeout=30)
        if resp.status_code != 200:
            print(f"  {resp.status_code} for {slug}", file=sys.stderr)
            continue
        Image.open(BytesIO(resp.content)).convert("RGBA").resize((size, size), Image.LANCZOS).save(out)
        have += 1
    print(f"  {have} of {len(wanted)} icons in {ICON_DIR}")


IMAGE_DELAY = 6.0   # seconds between image downloads, slower than pages (owner: don't trip tlidb's limits)


def _image_cards(html: str, folder: str) -> list[tuple[str, Tag]]:
    """(image url, its card) for every index card whose picture lives in `folder` on the cdn."""
    soup = BeautifulSoup(html, "html.parser")
    out = []
    for card in soup.select("div.d-flex.border-top"):
        img = card.select_one("img[src]")
        if img and f"/{folder}/" in img["src"]:
            out.append((img["src"], card))
    return out


def cmd_images(f: Fetcher) -> None:
    """Pictures for the editors, from tlidb's index and talent board pages: legendary gear and gear bases, legendary,
    god and Nether King slates, talent nodes, core talents, board emblems, Pactspirits, fates, heroes and their traits,
    followers and their skills, Ethereal Prisms and Hero Memories. Each picture is saved once at its own size
    as data/icons/<kind>/<file>.png (the game's art: kept out of git) and listed in data/json/images.json,
    which says which picture belongs to which item, slate or talent. Resumable: files already saved are skipped."""
    from io import BytesIO
    from PIL import Image

    index: dict[str, list] = {"gear": [], "slates": [], "board_icons": [], "core_talents": [], "nodes": []}
    downloads: dict[str, Path] = {}   # url -> file

    def keep(kind: str, url: str) -> str:
        name = re.sub(r"\.\w+$", "", url.rsplit("/", 1)[-1])
        downloads.setdefault(url, ICON_DIR / kind / f"{name}.png")
        return f"{kind}/{name}.png"

    for url, card in _image_cards(f.get("Legendary_Gear"), "NoAtlas_112_160"):
        a = card.select_one("div.flex-grow-1 a[href]")
        if not a:
            continue
        kind = "slates" if "/TalentSlate/" in url else "gear"
        index[kind].append({"slug": a["href"], "name": a.get_text(strip=True), "image": keep(kind, url)})
    for url, card in _image_cards(f.get("Divinity_Slate"), "NoAtlas_112_160"):
        a = card.select_one("div.flex-grow-1 a[href]")
        if a:   # one card per god and shape: the file name says which shape (Z1, L2, ...)
            index["slates"].append({"slug": a["href"], "name": a.get_text(strip=True), "image": keep("slates", url)})

    talent = BeautifulSoup(f.get("Talent"), "html.parser")
    pane = talent.select_one("div#Profession")
    boards = list(dict.fromkeys(a["href"] for a in (pane.select("div.flex-grow-1 > a[href]") if pane else [])
                                if _is_entry_link(a["href"])))
    for url, card in _image_cards(f.get("Talent"), "Atlas"):
        a = card.select_one("div.flex-grow-1 a[href]")
        if a:
            index["board_icons"].append({"slug": a["href"], "name": a.get_text(strip=True), "image": keep("talents", url)})
    for i, slug in enumerate(boards, 1):
        print(f"[{i}/{len(boards)}] {slug}")
        svg = next((s for s in BeautifulSoup(f.get(slug), "html.parser").find_all("svg") if s.select_one("g.nodes")), None)
        if svg is None:
            continue
        for img in svg.select("g.nodes > image"):
            url = img.get("xlink:href") or img.get("href")
            if not url:
                continue
            x, y = float(img["x"]), float(img["y"])
            if y < 0:
                name, _ = _tooltip(img)
                index["core_talents"].append({"board": slug, "name": name, "image": keep("talents", url)})
            else:   # the same grid as parse_talent_board: the image's top-left is 32 px up and left of the node centre
                index["nodes"].append({"board": slug, "col": round((x + 32 - BOARD_X0) / BOARD_DX),
                                       "row": round((y + 32 - BOARD_Y0) / BOARD_DY), "image": keep("talents", url)})

    # Index pages with one card per entry: (list in images.json, picture folder, pages, cdn folder of the pictures).
    # Gear bases share the gear folder; a base's slug matches its "slug" in gear_types.json.
    simple = [
        ("slates", "slates", ["Nether_Kings_Divinity"], "TalentSlate"),
        ("pactspirits", "pactspirits", ["Pactspirit"], "Pet"),
        ("fates", "fates", ["Destiny"], "DestinyFate"),
        ("heroes", "heroes", ["Hero"], "Portrait"),
        ("follower_skills", "skills", ["Modularization_Skill", "Tartarus_Skill", "Origin_Tartarus_Skill"], "CommonSkill"),
        ("followers", "followers", ["Follower"], "S16"),
        ("prisms", "prisms", ["Ethereal_Prism"], "Item"),
        ("memories", "memories", ["Hero_Memories"], "NoAtlas_112_160"),
        ("gear_bases", "gear", [t.replace(" ", "_") for t in GEAR_TYPES], "EquipCommon"),
    ]
    for key, kind, pages, folder in simple:
        entries = index.setdefault(key, [])
        for page in pages:
            for url, card in _image_cards(f.get(page), folder):
                a = card.select_one("div.flex-grow-1 a[href]")
                if a:
                    entry = {"slug": a["href"], "name": a.get_text(strip=True), "image": keep(kind, url)}
                    if key == "gear_bases":
                        entry["type"] = page.replace("_", " ")
                    entries.append(entry)
    # The Blending materials' pictures, kept for later use, and which rituals are Ultimate (tlidb's "Aromatic Talent"
    # ones): the item card draws a red pot beside those and an orange one beside the rest (the app draws the pot; the
    # game's flat pot is not on tlidb). The "marks" entries pair the two cauldron materials with the two kinds.
    belt = f.get("Belt")
    index["blending_materials"] = []
    for url, name in dict.fromkeys(re.findall(
            r'<img src="(https://cdn\.tlidb\.com/[^"]+/UI_Money_S10EquipEnchantMaterial_\d+_128\.webp)"[^>]*/>([^<]+?) Lv\.', belt)):
        index["blending_materials"].append({"name": name.strip(), "image": keep("marks", url)})
    aromatic = []
    for block, kind in re.findall(r'<div class="fw-bold pb-2">(.*?)</div><div>([^<]*Talent)[^<]*</div>', belt, re.S):
        name = re.match(r"\[([^\]]+)\]", re.sub(r"\s+", " ", re.sub(r"<[^>]+>", "", block)).strip())
        if kind.startswith("Aromatic") and name:
            aromatic.append(name.group(1).strip())
    index["marks"] = []
    for number, entry in (("07", {"name": "Blending"}), ("08", {"name": "Ultimate Blending", "rituals": aromatic})):
        url = re.search(rf'src="(https://cdn\.tlidb\.com/[^"]+/UI_Money_S10EquipEnchantMaterial_{number}_128\.webp)"', belt)
        if url:
            index["marks"].append({**entry, "image": keep("marks", url.group(1))})
    # Vorax limbs have no index cards: each one's picture is in its hover card, linked from the Craft page
    # (data-hover="?s=ItemBase%2F380004" on the "Vorax_Limb_Chest" link). Listed with the gear bases by limb name.
    vorax_by_slug = {n.replace(": ", "_").replace(" ", "_"): n for n in VORAX_TYPES}
    hovers = dict(re.findall(r'data-hover="(\?s=ItemBase%2F\d+)" href="([^"]+)"', f.get("Craft")))
    for hover, slug in sorted({(h, s) for h, s in hovers.items() if s in vorax_by_slug}, key=lambda p: p[1]):
        img = re.search(r'<img src="([^"]+)"', f.get("hover" + hover))
        if img:
            index["gear_bases"].append({"slug": slug, "name": vorax_by_slug[slug], "image": keep("gear", img.group(1)),
                                        "type": vorax_by_slug[slug]})
    # Pactspirit wheel nodes: each Pactspirit's page numbers its node pictures with data-level, matching "order" in
    # pactspirits.json (1-9 the branch, 10 the Major node, then the Undetermined and Destiny slots).
    index["pact_nodes"] = []
    for i, pact in enumerate(index["pactspirits"], 1):
        print(f"[{i}/{len(index['pactspirits'])}] {pact['slug']}")
        soup = BeautifulSoup(f.get(pact["slug"]), "html.parser")
        seen = set()
        for img in soup.select("img[data-level][src]"):
            level = img["data-level"]
            if "/Contract/" in img["src"] and level.isdigit() and level not in seen:
                seen.add(level)
                index["pact_nodes"].append({"pactspirit": pact["name"], "order": int(level), "image": keep("pactnodes", img["src"])})
    # Hero traits: one page per hero (the Hero page's cards link to them), the trait name in bold beside each picture.
    index["hero_traits"] = []
    for hero in index["heroes"]:
        for url, card in _image_cards(f.get(hero["slug"]), "HeroTraits"):
            name = card.select_one("div.flex-grow-1 .fw-bold")
            if name:
                index["hero_traits"].append({"hero": hero["slug"], "name": name.get_text(strip=True),
                                             "image": keep("traits", url)})
    write_json("images.json", index)
    print("  " + ", ".join(f"{k} {len(v)}" for k, v in index.items()))

    todo = [(u, p) for u, p in downloads.items() if f.refresh or not p.exists()]
    print(f"{len(downloads)} pictures, {len(todo)} to download (about {len(todo) * IMAGE_DELAY / 60:.0f} min)")
    last = 0.0
    for i, (url, out) in enumerate(todo, 1):
        for attempt in range(4):
            wait = IMAGE_DELAY - (time.monotonic() - last)
            if wait > 0:
                time.sleep(wait)
            last = time.monotonic()
            try:
                resp = f._session.get(url, timeout=30)
            except requests.RequestException as e:   # dropped connection or timeout: back off as for a 5xx
                backoff = 60 * (2 ** attempt)
                print(f"  {type(e).__name__} on {url}, backing off {backoff}s", file=sys.stderr, flush=True)
                time.sleep(backoff)
                continue
            if resp.status_code == 200:
                out.parent.mkdir(parents=True, exist_ok=True)
                Image.open(BytesIO(resp.content)).convert("RGBA").save(out)
                break
            if resp.status_code in (429, 500, 502, 503, 504):
                backoff = 60 * (2 ** attempt)   # a minute, then 2, 4, 8
                print(f"  {resp.status_code} on {url}, backing off {backoff}s", file=sys.stderr, flush=True)
                time.sleep(backoff)
                continue
            print(f"  {resp.status_code} for {url}", file=sys.stderr, flush=True)
            break
        if i % 25 == 0:
            print(f"  {i}/{len(todo)}", flush=True)
    have = sum(1 for p in downloads.values() if p.exists())
    print(f"  {have} of {len(downloads)} pictures in {ICON_DIR}")


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--delay", type=float, default=2.0, help="seconds between requests (default 2)")
    ap.add_argument("--refresh", action="store_true", help="ignore the cache and re-download")
    sub = ap.add_subparsers(dest="cmd", required=True)
    p = sub.add_parser("page"); p.add_argument("slug")
    sub.add_parser("skills")
    sub.add_parser("traits")
    sub.add_parser("boards")
    sp = sub.add_parser("skillpages"); sp.add_argument("slugs", nargs="+")
    sub.add_parser("altyouga")
    for kind in ("skills-all", "legendaries"):
        b = sub.add_parser(kind)
        b.add_argument("--dry-run", action="store_true", help="only count entries")
    t = sub.add_parser("tables"); t.add_argument("slug")
    sub.add_parser("gear")
    sub.add_parser("ids")
    sub.add_parser("crafting")
    sub.add_parser("mediums")
    sub.add_parser("canvas")
    sub.add_parser("prisms")
    sub.add_parser("slates")
    sub.add_parser("pactspirits")
    sub.add_parser("followers")
    sub.add_parser("skilltypes")
    sub.add_parser("modules")
    sub.add_parser("minions")
    sub.add_parser("images")
    ic = sub.add_parser("icons"); ic.add_argument("--size", type=int, default=96, help="icon size in px (default 96)")
    args = ap.parse_args(argv)

    f = Fetcher(delay=max(args.delay, 1.0), refresh=args.refresh)
    if args.cmd == "page":
        cmd_page(f, args.slug)
    elif args.cmd == "skills":
        cmd_skills(f, "Active_Skill", "active_skills.json")
    elif args.cmd == "traits":
        cmd_traits(f)
    elif args.cmd == "boards":
        cmd_boards(f)
    elif args.cmd == "skillpages":
        cmd_skillpages(f, args.slugs)
    elif args.cmd in ("skills-all", "legendaries"):
        cmd_bulk(f, "skills" if args.cmd == "skills-all" else "legendaries", args.dry_run)
    elif args.cmd == "altyouga":
        write_json("alternate_spacetime_youga.json", parse_alternate_youga(f.get("Alternate_Spacetime_Youga")))
    elif args.cmd == "ids":
        cmd_ids(f)
    elif args.cmd == "gear":
        cmd_gear(f)
    elif args.cmd == "images":
        cmd_images(f)
    elif args.cmd == "icons":
        cmd_icons(f, args.size)
    elif args.cmd == "pactspirits":
        cmd_pactspirits(f)
    elif args.cmd == "followers":
        cmd_followers(f)
    elif args.cmd == "skilltypes":
        cmd_skilltypes(f)
    elif args.cmd == "modules":
        cmd_modules(f)
    elif args.cmd == "minions":
        cmd_minions(f)
    elif args.cmd == "slates":
        cmd_slates(f)
    elif args.cmd == "prisms":
        cmd_prisms(f)
    elif args.cmd == "mediums":
        cmd_mediums(f)
    elif args.cmd == "canvas":
        cmd_canvas(f)
    elif args.cmd == "crafting":
        cmd_crafting(f)
    elif args.cmd == "tables":
        write_json(f"tables_{args.slug}.json", parse_tables(f.get(args.slug)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
