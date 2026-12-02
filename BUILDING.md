# Building TorchOfBuilding from source

The calculation engine is C++20 with no Qt dependency (`engine/`), the desktop app is Qt 6 Widgets (`app/`), and
the tests are Catch2 (`tests/`).

## Toolchain (Windows)

```powershell
winget install Kitware.CMake Ninja-build.Ninja Git.Git Python.Python.3.12
winget install Microsoft.VisualStudio.2022.BuildTools --override "--quiet --wait --add Microsoft.VisualStudio.Workload.VCTools --includeRecommended"
py -m pip install aqtinstall
py -m aqt install-qt windows desktop 6.8.0 win64_msvc2022_64 -O C:\Qt
```

## Build and test

From a **Developer PowerShell for VS 2022**:

```powershell
# Engine and tests only (no Qt needed)
cmake --preset engine-only
cmake --build --preset engine-debug
ctest --preset engine-debug

# The app
$env:QT_DIR = "C:\Qt\6.8.0\msvc2022_64"
cmake --preset msvc
cmake --build --preset msvc-release --target TorchOfBuilding
```

Run `windeployqt` on `build\msvc\app\Release\TorchOfBuilding.exe` once so it starts outside a Qt shell.
`tools\check.ps1` builds the engine and runs the tests; `tools\check.ps1 -Full` runs everything.

## Game data

Game data in `data/json/` comes from [tlidb.com](https://tlidb.com) through the scraper in `tools/scraper/`
(dev-only). The skill and item pictures (`data/icons/`) are the game's art and are not in the repository; the
scraper's `icons` command downloads them.

```powershell
cd tools/scraper
py -m venv .venv; .venv\Scripts\Activate.ps1
pip install -r requirements.txt
python tlidb_scraper.py page Ice_Shot          # one page, printed as JSON
python tlidb_scraper.py skills                 # all active skills
python tlidb_scraper.py icons                  # the skill and item pictures
```

Four tables come from elsewhere, the game tables of [tli-dps-calc](https://github.com/SheF1k/tli-dps-calc) (CC0):
`data/json/memory_base_stats.json` (Hero Memory base stats by rarity and level) with
`python tools/scraper/memory_base_stats.py <tli-dps-calc>/data/derived/memories.json`,
`data/json/legendary_tiers.json` (the lower tiers of legendary lines that lower-level legendaries roll) with
`python tools/scraper/legendary_tiers.py <tli-dps-calc>/data/derived`, `data/json/support_rules.json` (the
game's rules for which skills each support can support) with
`python tools/scraper/support_rules.py <tli-dps-calc>/data/derived`, and `data/json/affix_tiers.json` (the game's tiers
of crafted gear affixes that tlidb lacks) with `python tools/scraper/affix_tiers.py <tli-dps-calc>/data/derived`.

Requests are spaced at least 1 s apart (default 2 s) and every page is cached in `data/raw/`, so re-running only
re-parses. Use `--refresh` at the start of a new season.
