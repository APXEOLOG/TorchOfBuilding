TorchOfBuilding - internal alpha
================================

An offline build planner and DPS calculator for Torchlight Infinite, in the spirit of Path of Building.
This is an early test build for a few friends. Expect rough edges.

Running it
----------
1. Unzip the whole folder anywhere (keep the "data" folder next to TorchOfBuilding.exe).
2. Run TorchOfBuilding.exe. Windows may warn that the app is unrecognised (it is not signed yet):
   choose "More info" -> "Run anyway".
3. It opens the example build (data\builds\youga_ultimate_one.json). Use New / Open / Save in the
   toolbar for your own builds. Save them anywhere; they are plain JSON files.

Layout
------
Left: DPS with a full breakdown, and "Modifier lines" (every line and whether the calculator uses it).
Right: the editors.
  Hero         hero, trait tree, trait picks and the three Hero Memories
  Talents      four talent pages, core talents, Ethereal Prism and Inverse Image
  Slates       the Divinity Slate board: god and legendary slates, Sparks/Prairie/Space Rift copies;
               press "Edit layout" to drag, turn (R / right-click) and flip (F) slates, then Done
  Pactspirits  three Pactspirits with level, Fates, Kismets and the Undetermined Fate slot
  Follower     Recommendation Letter, innate and equipped Tartarus skills, supports and tempering
  Skills       5 active and 4 passive skill slots, support slots (with slot rules)
  Gear         inventory + equipped slots; "New item..." opens the crafter
  Config       enemy resistances and situational conditions (cursed, frozen, ...)

What works
----------
- DPS for spells and attacks: hits, crits, conversions, penetration, Frostbite, Tangles, Spell Burst,
  Multistrike, ailments (Ignite, Wilt, Trauma), Reaping, Deterioration, Blessings, Fervor and more.
- Crafting gear the way the game does (affix tiers by item level, corrosion, Blending, TOWER, Vorax).
- Hero Memories with base stats checked against in-game values.

Known gaps
----------
- Hero Revival (4th memory slot) is not modelled.
- Channelled skills, Sentries, Spirit Magi, Terra, Combos and defence are not calculated yet.
- Lines the calculator does not understand are listed under "Modifier lines" -> "Unsupported";
  they are left out of DPS, not guessed.

Reporting problems
------------------
Please send:
- a screenshot (the window title shows the version, e.g. "0.1.0-alpha.2"),
- your build file (File -> Save as),
- what you expected (an in-game DPS number or tooltip helps a lot).
