TorchOfBuilding - internal alpha
================================

An offline build planner and DPS calculator for Torchlight Infinite, in the spirit of Path of Building.
This is an early test build for a few friends. Expect rough edges.

TorchOfBuilding is a free, fan-made tool. It is not made, endorsed or supported by XD Inc., the developer and
publisher of Torchlight Infinite. Torchlight Infinite, its names and its art belong to XD Inc.

Running it
----------
1. Unzip the whole folder anywhere (keep the "data" folder next to TorchOfBuilding.exe).
2. Run TorchOfBuilding.exe. Windows may warn that the app is unrecognised (it is not signed yet):
   choose "More info" -> "Run anyway".
3. It opens the example build (data\builds\Mia_Sage_2.json, a Sage that matches its dummy run). Use File
   (New / Open / Save) in the toolbar for your own builds. Save them anywhere; they are plain JSON files.
   Three Youga builds, checked against dummy runs, are in data\builds (youga_ultimate_one.json,
   youga_myth_test.json, youga_lewis_test.json).

New in 0.2.0-alpha - please try these and tell me what feels off
----------------------------------------------------------------
- The Gear tab, laid out like the game's: item cards, hover cards (Details toggle) and an inventory search.
- "New item..." opens a wizard: slot, base type, rarity, item.
- The Crafter, laid out like the game's crafting screen, with the Organ Grafts tab on Vorax limbs.
- Core talents no longer stack, and "per X%" affixes count partial steps: some builds' DPS moves a little.
Full list, including earlier versions: PATCH_NOTES.txt next to this file, or Help -> Patch notes in
the app (they also open by themselves the first time a new version starts).

Layout
------
Left: Main (DPS and defences), the Sheet and Calcs tabs, and "Affixes" (every affix and whether the calculator uses it).
Right: the editors.
  Hero         hero, trait tree, trait picks, the three Hero Memories and Memory Revival
  Talents      four talent pages, core talents, Ethereal Prism and Inverse Image
  Slates       the Divinity Slate board: god and legendary slates, Sparks/Prairie/Space Rift copies;
               press "Edit layout" to drag, turn (R / right-click) and flip (F) slates, then Done
  Pactspirits  three Pactspirits with level, Fates, Kismets and the Undetermined Fate slot
  Follower     Recommendation Letter, innate and equipped Tartarus skills, supports and tempering
  Skills       5 active and 4 passive skill slots, support slots (with slot rules)
  Gear         worn slots and inventory as in game; "New item..." opens the wizard, then the Crafter
  Config       enemy resistances and situational conditions (cursed, frozen, ...)

What works
----------
- DPS for spells and attacks: hits, crits, conversions, penetration, Frostbite, Tangles, Spell Burst,
  Multistrike, ailments (Ignite, Wilt, Trauma), Reaping, Deterioration, Blessings, Fervor and more.
- Crafting gear the way the game does (affix tiers by item level, corrosion, Blending, TOWER, Vorax).
- Hero Memories with base stats checked against in-game values.

Known gaps
----------
- Sentries and Spirit Magi's own damage (their Origin buff on you is counted) are not calculated
  yet. Shadow Swamp, Shadow Shot and Fallen Star's per-wave Barrage bonus are not either.
- Affixes the calculator does not understand are listed under "Affixes" -> "Unsupported";
  they are left out of DPS, not guessed.

Reporting problems
------------------
Please send:
- a screenshot (the window title shows the version, e.g. "0.2.0-alpha"),
- your build file (File -> Save as),
- what you expected (an in-game DPS number or tooltip helps a lot).
