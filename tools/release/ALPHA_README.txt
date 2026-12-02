TorchOfBuilding - alpha
=======================

An offline build planner and DPS calculator for Torchlight Infinite, in the spirit of Path of Building.
This is an alpha: the numbers are checked against in-game dummy runs, but expect rough edges.

TorchOfBuilding is a free, fan-made tool. It is not made, endorsed or supported by XD Inc., the developer and
publisher of Torchlight Infinite. Torchlight Infinite, its names and its art belong to XD Inc.

Source code, new versions and bug reports: https://github.com/tlidpscalc/TorchOfBuilding
TorchOfBuilding is free software under the GNU General Public License v3.0 (LICENSE.txt).

Running it
----------
1. Unzip the whole folder anywhere (keep the "data" folder next to TorchOfBuilding.exe).
2. Run TorchOfBuilding.exe. Windows may warn that the app is unrecognised (it is not signed yet):
   choose "More info" -> "Run anyway".
3. It opens on a fresh build. Use File (New / Open / Save) in the toolbar for your builds; they are plain JSON
   files you can save anywhere. Example builds, checked against dummy runs, are in data\builds.

Updates: the app looks for a new version once a day and on Help -> Check for updates; "Update now" installs it
and reopens your build. Your builds are saved in Documents\TorchOfBuilding, so updates leave them alone.

What's new: PATCH_NOTES.txt next to this file, or Help -> Patch notes in the app (they also open by themselves
the first time a new version starts).

Layout
------
Left: Main (DPS and defences), the Sheet and Calcs tabs, and "Affixes" (every affix and whether the calculator uses it).
Above it, the Loadout bar: variations of one build (Ctrl+Tab, Ctrl+1..9).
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
  Dummy        a target dummy run read the way the game's meter reads it (press Recount)

What works
----------
- DPS for spells, attacks and minions: hits, crits, conversions, penetration, ailments, Multistrike, Spell Burst,
  Barrage, Blessings, curses, auras and much more, with several skills together under "Full DPS".
- Crafting gear the way the game does (affix tiers by item level, corrosion, Blending, TOWER, Vorax).
- Hero Memories with base stats checked against in-game values.

Known gaps
----------
- Affixes the calculator does not understand are listed under "Affixes" -> "Unsupported";
  they are left out of DPS, not guessed.

Reporting problems
------------------
Help -> Report a bug in the app, or open an issue at https://github.com/tlidpscalc/TorchOfBuilding/issues with:
- a screenshot (the window title shows the version, e.g. "0.10.0-alpha"),
- your build file (File -> Save as),
- what you expected (an in-game DPS number or tooltip helps a lot).
