# TorchOfBuilding

## An offline build planner and DPS calculator for Torchlight Infinite

Join the TorchOfBuilding Discord at https://discord.gg/t8htdDwbqK to discuss about the app, post findings and be notified when a new version releases. 

<p float="middle">
  <img alt="Talents tab with the character sheet" src="docs/screenshots/Talents.png" width="48%" />
  <img alt="Divinity Slates board with a slate's card" src="docs/screenshots/slates.png" width="48%" />
</p>

> **Alpha.** TorchOfBuilding is in active development. Numbers are checked against in-game dummy runs where we
> can, but some mechanics are still being worked out. If something looks wrong, please
> [report it](#reporting-bugs-and-sharing-builds).

### Features

* Plan and Test In-Game Builds:
  * Hero traits & Hero Memories
  * Talent pages, core talents, prisms and Inverse Image
  * Divinity Slates, with an optimizer
  * Pactspirits, their nodes and Fates
  * Follower and Synthetic Troops, Spirit Magi
  * Active and passive skills, supports and Activation Medium
  * Gear, with an in-game-style Crafter (affix tiers, corrosion, legendaries)
* See what a build does:
  * DPS for the main skill, or several skills added up ("Full DPS")
  * A character sheet like the game's, with every stat's sources
  * The full calculation, step by step
  * Every affix line, and whether the calculator reads it
  * Defences: life, mana, energy shield, armor, evasion, resistances 
* Find upgrades:
  * Hover a talent, Pactspirit node or support to see what it is worth in DPS
  * Stat weights for common affixes, and what each part of the build adds
  * A training dummy that plays a fight hit by hit and reads it as the game's meter does with buff/debuff uptime
* Keep and share builds:
  * Build Loadouts: variations of one build, switched in one click
  * Share codes: a whole build as one line of text to paste in a chat
  * Undo and redo, autosave and crash recovery
* Import your character from the game (see below)
* Works offline; checks GitHub for new versions and updates itself

<p float="middle">
  <img alt="Hero traits" src="docs/screenshots/hero.png" width="48%" />
  <img alt="Pactspirits page" src="docs/screenshots/pactspirits.png" width="48%" />
</p>
<p float="middle">
  <img alt="Crafter on the Gear tab" src="docs/screenshots/crafter.png" width="68%" />
  <img alt="Item card with what the item is worth in DPS" src="docs/screenshots/Item%20Hover.png" width="28%" />
</p>
<p float="middle">
  <img alt="Advanced Dummy with its DPS chart and buff timeline" src="docs/screenshots/Dummy.png" width="60%" />
</p>

## Download

Get the latest zip from the [Releases page](https://github.com/tlidpscalc/TorchOfBuilding/releases), unzip it
anywhere and run `TorchOfBuilding.exe` (Windows 10 or 11, 64-bit). No installer is needed.

The app looks for a new version once a day (**Settings → Check for updates on start**) and on
**Help → Check for updates**. Updating keeps your builds: new builds are saved in `Documents\TorchOfBuilding`,
outside the app's folder. Example builds are in `data\builds` (**File → Open**).

## Importing from the game

**Import / Share → Import from game...** reads your character from the game's own log file:

1. Log in to the character in Torchlight Infinite (the game writes it to its log at login).
2. In TorchOfBuilding, choose **Game folder...** and pick the folder Torchlight Infinite is installed in.
3. Tick the parts to import (hero, talents, slates, Pactspirits, skills, gear) and press **Import**.

The log stays on your PC. Anything the import could not read is listed on the tab it belongs to. The log sometimes leaves certain elements out. It's highly recommended you do one quick pass after every import.

## Reporting bugs and sharing builds

* **Help → Report a bug** sends a report as a public
  [GitHub issue](https://github.com/tlidpscalc/TorchOfBuilding/issues), with your build and a picture of the
  window if you tick them. You can also open an issue yourself.
* **Settings → Share builds to improve the calculator** (off unless you say yes) sends saved and imported builds
  with the affix lines the calculator cannot read yet.

[PRIVACY.md](PRIVACY.md) shows you what data is being collected so you can decide to opt-in.

## Community

Questions, build talk and new versions on the [TorchOfBuilding Discord](https://discord.gg/t8htdDwbqK) (also
**Help → Join the Discord**). Bug reports from the app and each new release are posted there too.

## Changelog

What changed in each version: [PATCH_NOTES.txt](tools/release/PATCH_NOTES.txt), also on each
[release](https://github.com/tlidpscalc/TorchOfBuilding/releases).

## Building from source

See [BUILDING.md](BUILDING.md) for the toolchain, build and test commands, and where the game data comes from
([tlidb.com](https://tlidb.com)).

## Licence

TorchOfBuilding is free software under the [GNU General Public License v3.0](LICENSE).

TorchOfBuilding is a fan-made tool. It is not affiliated with or endorsed by XD or the makers of Torchlight
Infinite. Torchlight Infinite, its names and its art belong to their owners.
