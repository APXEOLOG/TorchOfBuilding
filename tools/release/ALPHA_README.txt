TorchOfBuilding - internal alpha
================================

An offline build planner and DPS calculator for Torchlight Infinite, in the spirit of Path of Building.
This is an early test build for a few friends. Expect rough edges.

Running it
----------
1. Unzip the whole folder anywhere (keep the "data" folder next to TorchOfBuilding.exe).
2. Run TorchOfBuilding.exe. Windows may warn that the app is unrecognised (it is not signed yet):
   choose "More info" -> "Run anyway".
3. It opens the example build (data\builds\youga_ultimate_one.json). Use File (New / Open / Save) in the
   toolbar for your own builds. Save them anywhere; they are plain JSON files.
   Two more Youga builds, checked against dummy runs, are in data\builds (youga_myth_test.json,
   youga_lewis_test.json).

New in alpha.8 - please try these and tell me what feels off
-------------------------------------------------------------
- The DPS tab is now "Main": DPS on top, and your Life, Energy Shield and Mana below, drawn like
  the in-game orbs, with Sealed Mana and Sealed Life from your auras. Check the numbers against
  your character in game.
- Channelled skills (Beams, Thundercloud, Ring of Blades, Howling Gale, Whirlwind, Inexhaustible
  Barrage, Savage Charge, Charged Pummel) and Slash-Strike skills are calculated.
- Projectile Quantity and the Shotgun Effect: only skills with a Shotgun Effect hit the dummy with
  every projectile.
- Undo / Redo, Recent builds, search on Sheet, Calcs and Modifier lines, and autosave: if the app
  closes unexpectedly, your unsaved build is offered back the next time.
Full list, including earlier alphas: PATCH_NOTES.txt next to this file, or Help -> Patch notes in
the app (they also open by themselves the first time a new version starts).

Layout
------
Left: Main (DPS and defences), the Sheet and Calcs tabs, and "Modifier lines" (every line and whether the calculator uses it).
Right: the editors.
  Hero         hero, trait tree, trait picks, the three Hero Memories and Memory Revival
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
- Sentries, Spirit Magi's own damage (their Origin buff on you is counted) and Terra are not
  calculated yet. Defences are Life, Energy Shield, Mana and seals only (no Armor, Evasion or
  resistances yet).
- Lines the calculator does not understand are listed under "Modifier lines" -> "Unsupported";
  they are left out of DPS, not guessed.

Reporting problems
------------------
Please send:
- a screenshot (the window title shows the version, e.g. "0.1.0-alpha.8"),
- your build file (File -> Save as),
- what you expected (an in-game DPS number or tooltip helps a lot).
