# For the maintainer: publishes a source-only GitHub release of the version in VERSION, so watchers are told.
#   powershell -ExecutionPolicy Bypass -File tools\make_release.ps1                 dry run: checks, shows what it would do
#   powershell -ExecutionPolicy Bypass -File tools\make_release.ps1 -Go             tags, pushes the tag, creates the release
#   ... -RefreshList [-SwitchHost <ip>]   first fetch shaders\pipeline_list.bin from the console (ftp, read only there)
# No files are attached: GitHub adds the source archives itself. The notes are CHANGELOG.md's section of that version.
# The commit must be pushed already; the only push made here is the tag's.
param([switch]$Go, [switch]$RefreshList, [string]$SwitchHost = "")
$ErrorActionPreference = "Continue"
$root = Split-Path -Parent $PSScriptRoot
Set-Location $root
function Stop-Release($text) { Write-Host "make_release: $text" -ForegroundColor Red; exit 1 }

if ($RefreshList) {
    $remote = Join-Path $root "..\playbooks\tools\switch_remote.py"
    if (-not (Test-Path $remote)) { $remote = Join-Path $root "tools\switch_remote.py" }
    $new = Join-Path $env:TEMP "rm_pipeline_list.bin"
    if (Test-Path $new) { Remove-Item $new }
    $a = @($remote)
    if ($SwitchHost) { $a += "--host", $SwitchHost }
    $a += "--root", "/switch/remember-me-nx", "get", "pipeline_list.bin", $new
    & python @a
    if ($LASTEXITCODE -ne 0 -or -not (Test-Path $new)) { Stop-Release "could not fetch pipeline_list.bin from the console" }
    $head = [IO.File]::ReadAllBytes($new)[0..3]
    if ([Text.Encoding]::ASCII.GetString($head) -ne "RNPL") { Stop-Release "the fetched file is not a pipeline list" }
    $list = Join-Path $root "shaders\pipeline_list.bin"
    if ((Get-FileHash $new).Hash -ne (Get-FileHash $list).Hash) {
        if ((Get-Item $new).Length -lt (Get-Item $list).Length) {
            Stop-Release "the console's list is smaller than the repository's ($new): not taking it by itself"
        }
        Copy-Item $new $list -Force
        Stop-Release "shaders\pipeline_list.bin is new: commit and push it, then run this again"
    }
    Write-Host "shaders\pipeline_list.bin is the console's already"
}

$version = (Get-Content (Join-Path $root "VERSION") -TotalCount 1).Trim()
if ($version -notmatch '^\d+\.\d+\.\d+$') { Stop-Release "VERSION is not x.y.z: '$version'" }
$tag = "v$version"

$notes = New-Object System.Collections.Generic.List[string]
$in = $false
foreach ($line in Get-Content (Join-Path $root "CHANGELOG.md") -Encoding UTF8) {
    if ($line -match '^## ') { $in = $line -match "^## $([regex]::Escape($version))\b"; continue }
    if ($in) { $notes.Add($line) }
}
$text = ($notes -join "`n").Trim()
if (-not $text) { Stop-Release "CHANGELOG.md has no '## $version' section" }

if (git status --porcelain) { Stop-Release "the tree has uncommitted or untracked files (git status)" }
git rev-parse -q --verify "refs/tags/$tag" *> $null
if ($LASTEXITCODE -eq 0) { Stop-Release "the tag $tag exists already: raise VERSION" }
if (git ls-remote --tags origin "refs/tags/$tag") { Stop-Release "the tag $tag exists on GitHub already: raise VERSION" }
if (-not (git branch -r --contains HEAD)) { Stop-Release "HEAD is not pushed yet" }

$gh = (Get-Command gh -ErrorAction SilentlyContinue).Source
if (-not $gh) {
    $local = Join-Path $root "..\tools\gh\bin\gh.exe"
    if (Test-Path $local) { $gh = $local }
  $local2 = Join-Path $root "..\toolchain\gh\bin\gh.exe"  # the maintainer PC's portable gh (2026-12-14)
  if (-not $gh -and (Test-Path $local2)) { $gh = $local2 }
}
if (-not $gh) { Stop-Release "the GitHub CLI (gh) is not installed: https://cli.github.com/ , then 'gh auth login'" }

$notesFile = Join-Path $env:TEMP "rm_release_notes.md"
[IO.File]::WriteAllText($notesFile, $text + "`n")
Write-Host "release $tag of commit $(git rev-parse --short HEAD), source only. Notes:`n"
Write-Host $text
if (-not $Go) { Write-Host "`ndry run: nothing tagged or published. Add -Go to do it."; exit 0 }

git tag -a $tag -m "Remember Me NX $version"
if ($LASTEXITCODE -ne 0) { Stop-Release "git tag failed" }
git push origin "refs/tags/$tag"
if ($LASTEXITCODE -ne 0) { git tag -d $tag; Stop-Release "pushing the tag failed" }
& $gh release create $tag --verify-tag --title "Remember Me NX $version" --notes-file $notesFile
if ($LASTEXITCODE -ne 0) { Stop-Release "gh release create failed (the tag $tag is on GitHub already)" }
