# Checks, in Release (10-16x faster than Debug: the Crafter self-check 8 s instead of 126 s).
#   tools\check.ps1                 quick: function sizes, engine + tests (pinned build DPS included);
#                                   -Tests "<regex>" runs only those
#   tools\check.ps1 -Full           before a commit: also the Debug test suite, the app (Release) and the Crafter
#                                   self-check, and lowers tools\function_budget.txt where a listed function shrank
# Run from anywhere; it sets up the MSVC environment itself.
param([switch]$Full, [string]$Tests = "")

$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSScriptRoot
$vcvars = "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat"
# An object that took longer than this to compile gets a WARN line; it does not fail the check (owner, 2026-11-09).
$slowCompileSecs = 30
$started = Get-Date
$failed = @()

function Step([string]$name, [string]$command, [string]$needs = "", [switch]$NoVcvars, [switch]$ShowOutput) {
    # A step whose build failed would check the old program: skip it.
    if ($needs -and $script:failed -contains $needs) { Write-Host ("skip  {0} ({1} failed)" -f $name, $needs); $script:failed += $name; return }
    $t = Get-Date
    $setup = if ($NoVcvars) { "" } else { "`"$vcvars`" >nul 2>nul && " }
    $out = cmd /c "$setup cd /d `"$root`" && $command 2>&1"
    $ok = $LASTEXITCODE -eq 0
    $secs = [int]((Get-Date) - $t).TotalSeconds
    if ($ok) {
        Write-Host ("ok    {0} ({1} s)" -f $name, $secs)
        if ($ShowOutput) { $out | ForEach-Object { Write-Host "      $_" } }
    }
    else {
        Write-Host ("FAIL  {0} ({1} s)" -f $name, $secs)
        $out | Select-String -Pattern "error|FAILED|Failed|CHANGED|FAIL " | Select-Object -First 30 | ForEach-Object { Write-Host "      $_" }
        $script:failed += $name
    }
}

# Objects that took over $slowCompileSecs to compile, from a build tree's Ninja log (the latest entry per object). MSVC's
# optimizer is superlinear in a function's size, so a function that grows too big shows up here first (calculateOnce
# once took 207 s; see "Compile time" in CLAUDE.md).
function SlowObjects([string]$tree) {
    $log = Join-Path $root "$tree\.ninja_log"
    if (-not (Test-Path $log)) { return }
    $latest = @{}
    foreach ($line in [IO.File]::ReadAllLines($log)) {
        $f = $line.Split("`t")
        if ($f.Count -ge 4 -and $f[3].EndsWith(".obj")) { $latest[$f[3]] = ([int64]$f[1] - [int64]$f[0]) / 1000.0 }
    }
    foreach ($obj in ($latest.Keys | Sort-Object)) {
        $secs = $latest[$obj]
        $path = if ([IO.Path]::IsPathRooted($obj)) { $obj } else { Join-Path $root "$tree\$obj" }
        if ($secs -le $slowCompileSecs -or -not (Test-Path $path)) { continue }   # quick enough, or a source since removed
        # engine/CMakeFiles/tob_engine.dir/Release/src/SkillDps.cpp.obj -> engine/src/SkillDps.cpp (Release)
        $name = $obj
        if ($obj -match '^(.*?)/?CMakeFiles/[^/]+\.dir/([^/]+)/(.+)\.obj$') { $name = ("{0}/{1} ({2})" -f $matches[1], $matches[3], $matches[2]).TrimStart('/') }
        Write-Host ("WARN  {0} took {1:N0} s to compile (over {2} s)" -f $name, $secs, $slowCompileSecs)
    }
}

# Functions over 400 lines may not grow, and no other may cross 400 (tools\function_budget.txt).
$budget = if ($Full) { " --tighten" } else { "" }
Step "function sizes" "python tools\function_sizes.py$budget" -NoVcvars -ShowOutput

$filter = if ($Tests) { " -R `"$Tests`"" } else { "" }
Step "engine build (Release)" "cmake --build --preset engine-release"
SlowObjects "build\engine"
Step "tests (Release)$filter" "ctest --preset engine-release$filter" "engine build (Release)"

if ($Full) {
    Step "engine build (Debug)" "cmake --build --preset engine-debug"
    Step "tests (Debug)" "ctest --preset engine-debug" "engine build (Debug)"
    # The whole app once, in Release: tob_app_linkcheck links TorchOfBuilding.exe's objects to another file, so the exe
    # itself is left alone (the owner may have it open; its link would fail) and rebuilding it afterwards is a link.
    Step "app and Crafter build (Release)" "cmake --build --preset msvc-release --target tob_craft_selftest tob_app_linkcheck"
    SlowObjects "build\msvc"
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
    Step "Crafter self-check (Release)" "build\msvc\app\Release\tob_craft_selftest.exe data" "app and Crafter build (Release)"
}

$total = [int]((Get-Date) - $started).TotalSeconds
if ($failed.Count -eq 0) { Write-Host "all passed ($total s)"; exit 0 }
Write-Host ("{0} failed: {1} ({2} s)" -f $failed.Count, ($failed -join ", "), $total)
exit 1
