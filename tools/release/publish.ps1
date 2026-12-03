# Publishes dist\TorchOfBuilding-<version>.zip as a GitHub release (tag v<version> on the current commit), with
# that version's section of PATCH_NOTES.txt as the release notes. Needs the GitHub CLI signed in (gh auth login).
# Run package.ps1 first. Alpha and beta versions are marked as pre-releases. -Draft leaves it unpublished.
param([Parameter(Mandatory)][string]$Version, [switch]$Draft)

$ErrorActionPreference = "Stop"
$root = Resolve-Path "$PSScriptRoot\..\.."
$gh = (Get-Command gh -ErrorAction SilentlyContinue).Source
if (-not $gh) { $gh = "C:\Program Files\GitHub CLI\gh.exe" }
$zip = Join-Path $root "dist\TorchOfBuilding-$Version.zip"
if (-not (Test-Path $zip)) { throw "not found: $zip (run package.ps1 -Version $Version first)" }
$tag = "v$Version"
# The app's updater checks the download against this before it replaces anything (app/Updater.cpp).
$sha = "$zip.sha256"
$sumLine = "{0}  {1}`n" -f (Get-FileHash $zip -Algorithm SHA256).Hash.ToLower(), (Split-Path $zip -Leaf)
[IO.File]::WriteAllText($sha, $sumLine)

# The release is the commit the package was built from: nothing may be left uncommitted or unpushed.
git -C $root fetch -q origin
$head = git -C $root rev-parse HEAD
if ($head -ne (git -C $root rev-parse origin/main)) { throw "HEAD is not origin/main: push (or pull) first" }

# This version's notes: from its "<version>" heading to the next version heading.
$lines = Get-Content "$PSScriptRoot\PATCH_NOTES.txt" -Encoding UTF8
$start = [Array]::IndexOf($lines, $Version)
if ($start -lt 0) { throw "PATCH_NOTES.txt has no section for $Version" }
$end = $start + 2
while ($end -lt $lines.Count -and -not ($lines[$end] -match '^\d+\.\d+\.\d+' -and $lines[$end + 1] -match '^-+$')) { $end++ }
$notes = Join-Path $env:TEMP "tob-release-notes-$Version.md"
$body = ($lines[($start + 2)..($end - 1)] -join "`n").Trim()
$body += "`n`nDownload **TorchOfBuilding-$Version.zip** below, unzip it anywhere and run TorchOfBuilding.exe (README.txt inside)."
[IO.File]::WriteAllText($notes, $body)

if (-not (git -C $root tag -l $tag)) { git -C $root tag -a $tag -m "TorchOfBuilding $Version" $head }
git -C $root push -q origin $tag

$flags = @()
if ($Version -match 'alpha|beta') { $flags += "--prerelease" }
if ($Draft) { $flags += "--draft" }
& $gh release create $tag $zip $sha --repo tlidpscalc/TorchOfBuilding --title "TorchOfBuilding $Version" --notes-file $notes @flags
if ($LASTEXITCODE -ne 0) { throw "gh release create failed" }

# Announce it on Discord when TOB_DISCORD_RELEASE_WEBHOOK is set (an announcements channel's webhook URL; keep it out
# of the repo: [Environment]::SetEnvironmentVariable("TOB_DISCORD_RELEASE_WEBHOOK", "<url>", "User")). Drafts are not
# announced. The release is already out, so a Discord failure only warns.
$webhook = $env:TOB_DISCORD_RELEASE_WEBHOOK
if ($webhook -and -not $Draft) {
    $page = "https://github.com/tlidpscalc/TorchOfBuilding/releases/tag/$tag"
    $text = ($lines[($start + 2)..($end - 1)] -join "`n").Trim()
    if ($text.Length -gt 3900) { $text = $text.Substring(0, 3900) + "`n..." }   # an embed's description holds 4096
    $message = @{
        content = "**TorchOfBuilding $Version** is out. The app offers the update on its next start, or download it: $page"
        embeds = @(@{ title = "What changed in $Version"; url = $page; description = $text; color = 0xE8822A })
        allowed_mentions = @{ parse = @() }
    } | ConvertTo-Json -Depth 5
    try {
        [Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12   # PowerShell 5.1 defaults below it
        Invoke-RestMethod -Method Post -Uri $webhook -ContentType "application/json; charset=utf-8" `
            -Body ([Text.Encoding]::UTF8.GetBytes($message)) | Out-Null
        Write-Host "Announced on Discord"
    } catch {
        Write-Warning "Discord announcement failed: $($_.Exception.Message)"
    }
}
