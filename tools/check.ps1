# Checks, in Release (10-16x faster than Debug: the Crafter self-check 8 s instead of 126 s).
#   tools\check.ps1                 quick: engine + tests (pinned build DPS included); -Tests "<regex>" runs only those
#   tools\check.ps1 -Full           before a commit: also the Debug test suite, the app and the Crafter self-check
# Run from anywhere; it sets up the MSVC environment itself.
param([switch]$Full, [string]$Tests = "")

$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSScriptRoot
$vcvars = "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat"
$started = Get-Date
$failed = @()

function Step([string]$name, [string]$command, [string]$needs = "") {
    # A step whose build failed would check the old program: skip it.
    if ($needs -and $script:failed -contains $needs) { Write-Host ("skip  {0} ({1} failed)" -f $name, $needs); $script:failed += $name; return }
    $t = Get-Date
    $out = cmd /c "`"$vcvars`" >nul 2>nul && cd /d `"$root`" && $command 2>&1"
    $ok = $LASTEXITCODE -eq 0
    $secs = [int]((Get-Date) - $t).TotalSeconds
    if ($ok) { Write-Host ("ok    {0} ({1} s)" -f $name, $secs) }
    else {
        Write-Host ("FAIL  {0} ({1} s)" -f $name, $secs)
        $out | Select-String -Pattern "error|FAILED|Failed|CHANGED|FAIL " | Select-Object -First 30 | ForEach-Object { Write-Host "      $_" }
        $script:failed += $name
    }
}

$filter = if ($Tests) { " -R `"$Tests`"" } else { "" }
Step "engine build (Release)" "cmake --build --preset engine-release"
Step "tests (Release)$filter" "ctest --preset engine-release$filter" "engine build (Release)"

if ($Full) {
    Step "engine build (Debug)" "cmake --build --preset engine-debug"
    Step "tests (Debug)" "ctest --preset engine-debug" "engine build (Debug)"
    # The Release app itself is left alone: the owner may have it open (the link would fail); Debug builds it.
    Step "Crafter build (Release)" "cmake --build --preset msvc-release --target tob_craft_selftest"
    Step "app build (Debug)" "cmake --build --preset msvc-debug --target TorchOfBuilding"
    $env:QT_QPA_PLATFORM = "offscreen"
    # The game pictures (data\icons) are kept out of git, so a git worktree has none: the self-check then reads the main
    # checkout's (TOB_ICON_DIR; owner, 2026-11-09), nothing copied or linked, and still checks this tree's JSON and builds.
    $env:TOB_ICON_DIR = $null
    if (-not (Test-Path (Join-Path $root "data\icons\talents"))) {
        try { $common = git -C $root rev-parse --path-format=absolute --git-common-dir 2>$null } catch { $common = $null }
        $icons = if ($common) { Join-Path (Split-Path -Parent $common) "data\icons" } else { "" }
        if ($icons -and (Test-Path (Join-Path $icons "talents"))) { $env:TOB_ICON_DIR = $icons }
        else { Write-Host "note  no game pictures (data\icons): the Crafter self-check skips its picture checks" }
    }
    $env:QT_PLUGIN_PATH = "C:\Qt\6.8.0\msvc2022_64\plugins"
    $env:PATH = "C:\Qt\6.8.0\msvc2022_64\bin;$env:PATH"
    Step "Crafter self-check (Release)" "build\msvc\app\Release\tob_craft_selftest.exe data" "Crafter build (Release)"
}

$total = [int]((Get-Date) - $started).TotalSeconds
if ($failed.Count -eq 0) { Write-Host "all passed ($total s)"; exit 0 }
Write-Host ("{0} failed: {1} ({2} s)" -f $failed.Count, ($failed -join ", "), $total)
exit 1
