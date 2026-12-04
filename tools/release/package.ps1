# Packages a Release build into dist\TorchOfBuilding-<version>\ and a zip next to it.
# Run from a VS Developer PowerShell after: cmake --preset msvc; cmake --build --preset msvc-release --target TorchOfBuilding
# -StartBuild <build.json>: the package also ships that build and opens on it (data\start_build.txt names it); without
# it the app starts on a fresh build.
param([string]$Version = "0.11.2-alpha", [string]$StartBuild = "")

$ErrorActionPreference = "Stop"
$root = Resolve-Path "$PSScriptRoot\..\.."
$name = "TorchOfBuilding-$Version"
$out = Join-Path $root "dist\$name"
$qt = $env:QT_DIR
if (-not $qt) { $qt = [Environment]::GetEnvironmentVariable('QT_DIR', 'Machine') }

if (Test-Path $out) { Remove-Item $out -Recurse -Force }
New-Item -ItemType Directory -Force "$out\data\json", "$out\data\builds" | Out-Null

Copy-Item "$root\build\msvc\app\Release\TorchOfBuilding.exe" $out
# Game data (scrape failure logs are not needed) and the example build.
Get-ChildItem "$root\data\json\*.json" | Where-Object { $_.Name -notlike "*_failures.json" } | Copy-Item -Destination "$out\data\json"
# Only the builds kept in git: other files in data\builds are the owner's own and stay out of the package.
git -C $root ls-files "data/builds/*.json" | ForEach-Object { Copy-Item (Join-Path $root $_) "$out\data\builds" }
if ($StartBuild) {
    if (-not (Test-Path $StartBuild)) { throw "start build not found: $StartBuild" }
    Copy-Item $StartBuild "$out\data\builds"
    [IO.File]::WriteAllText("$out\data\start_build.txt", (Split-Path $StartBuild -Leaf))
}
# Skill icons (scraper "icons"; not in git). The testers' build ships them; without them the app paints hexes.
if (-not (Test-Path "$root\data\icons\*.png")) {
    throw "data\icons is empty: run tools\scraper ... tlidb_scraper.py icons first"
}
New-Item -ItemType Directory -Force "$out\data\icons" | Out-Null
Copy-Item "$root\data\icons\*.png" "$out\data\icons"
# Slate, talent, prism, Pactspirit, Pactspirit node, Fate and gear pictures (scraper "images"; not in git), indexed by
# data\json\images.json, and the sharper slate pictures cut from in-game screenshots (tools\art\slates_from_screenshot.py).
# The Gear tab shows the legendary, base and Vorax limb pictures in gear\.
# The Follower tab shows the Tartarus skill pictures in skills\ and the followers' head icons in followers\.
# The Hero page shows the hero portraits in heroes\, trait icons in traits\, memories in memories\ and the Scent Bottle
# Ingredients in ingredients\ (cut from the owner's game screenshots).
# The Talents tab shows each god's splash art and portrait from talent_art\ (tools\art\talent_art_from_screenshots.py),
# and item cards show the blending marks from marks\ (scraper "images").
foreach ($sub in "slates", "slates_hd", "talents", "talent_art", "marks", "pactspirits", "fates", "pactnodes", "prisms", "gear",
         "skills", "followers", "heroes", "traits", "memories", "ingredients") {
    if (Test-Path "$root\data\icons\$sub") { Copy-Item "$root\data\icons\$sub" "$out\data\icons\$sub" -Recurse }
}
Copy-Item "$PSScriptRoot\ALPHA_README.txt" "$out\README.txt"
Copy-Item "$PSScriptRoot\PATCH_NOTES.txt" "$out\PATCH_NOTES.txt"
Copy-Item "$PSScriptRoot\..\..\LICENSE" "$out\LICENSE.txt"
# Marks a packaged copy: only one may update itself (app/Updater.h); a checkout updates through git.
[IO.File]::WriteAllText("$out\data\package.json", "{`"version`": `"$Version`"}")

# Qt libraries and plugins, plus the Visual C++ runtime so testers need nothing installed.
& "$qt\bin\windeployqt.exe" --release --no-compiler-runtime --no-translations --no-opengl-sw "$out\TorchOfBuilding.exe" | Out-Null
# The runtime DLLs themselves (windeployqt would add the vc_redist installer instead).
$crt = Get-ChildItem "$env:VCToolsRedistDir\x64" -Directory -Filter "Microsoft.VC*.CRT" | Select-Object -First 1
if (-not $crt) { throw "Visual C++ runtime not found; run from a VS Developer PowerShell" }
Copy-Item "$($crt.FullName)\msvcp140.dll", "$($crt.FullName)\vcruntime140.dll", "$($crt.FullName)\vcruntime140_1.dll" $out

$zip = Join-Path $root "dist\$name.zip"
if (Test-Path $zip) { Remove-Item $zip -Force }
Compress-Archive -Path $out -DestinationPath $zip
"{0}  {1:N1} MB" -f $zip, ((Get-Item $zip).Length / 1MB)
