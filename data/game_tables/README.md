# Game tables kept for later

Tables from the game's client files, taken from [tli-dps-calc](https://github.com/SheF1k/tli-dps-calc)'s `data/derived`
(CC0) by `python tools/scraper/game_tables.py <tli-dps-calc>/data/derived`. Nothing in the app or engine reads them,
and the release package leaves them out. Their entries are numbers with no names: they are kept so ids met later (in
the game log, on tlidb or in another tool) can be looked up, and named here when they are.

## character_buffs.json

2,112 buffs (2,153 with variants). Most likely the game's one buff table for every actor, so enemy debuffs and
ailments are probably in it too, but nothing marks an entry as a buff or a debuff.

Each entry: `id`, and per variant:

- `buffTags`: tag ids (`tags.json`, no names). 1,564 variants have none.
- `tickInterval`: seconds between the buff's updates (0.5 for most; 0.1, 1, 0.01, 0.3, ...).
- `duration`: seconds; -1 on 2,139 of 2,153 variants, where whatever applies the buff sets it.
- `actionId`: what the buff does, by number (1001, 1005, 1023, ...; no names).
- `damageId`: on the 53 variants that deal damage, the damage entry (tli-dps-calc's `skill-damage.json` ids).

Known so far (2026-12-03):

| Buff | What it is | How we know |
|---|---|---|
| 10152 | Path of Flames' damage over time (damage 161) | tli-dps-calc ties damage 161 to Path of Flames' skill (stone 1340) |
| 10180 | Mind Control's damage over time (damage 251) | damage 251 is Mind Control's (stone 1390) |
| 81930 | probably Boundless Sanctuary (Rosa's trait: +5% additional Elemental Damage per enemy inside Realm of Mercury), tag 5200066 | the owner's in-combat sheet tooltip (2026-12-03, GRosa2) lists it under Buff Effect Source as `char_buff\|name\|81930_0` x1.25: the Elite dummy's 5 enemies x 5%, and no other source on that build is +25% |
| 81614 | named by an area modifier's effect | the only buff id in the owner's 2026-12-02 `UE_game.log` (49 MB), in an area's `replaceAffixEffect` ("bUseBuffCfgId": true, "buff": 81614), with no name |

The game log of 2026-12-02 logs no buffs being gained or lost (no `BuffId`, `AddBuff` or similar), so it names
none. A log with more in it (another login, combat, a buff's tooltip) may.

## tags.json

822 tag ids with a namespace (mostly none), no names. Buff tags (5100xxx, 52000xx) and skill tags (6000xxx, used
by `data/json/support_rules.json`) are among them.
