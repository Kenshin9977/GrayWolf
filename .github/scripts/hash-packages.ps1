# Builds the hash packages into -Out with the GrayWolf.exe given: the hand-maintained base (asset
# package_index.zip of the prerelease tagged `hash-packages`: BO3 script hashes, BO4 recovered
# names, ...) with echo000/cod-name-db's current CSVs merged over it by update-name-db, the
# names of tools/hash-names merged over those (import-hash-csv), and
# hash-slinging-slasher's names (import-hash-slinger: hash_slinger*.wni). Used by the release
# (build.yml) and by the rebuild of a release's packages when their sources move
# (hash-packages.yml).
#
# -SourcesOnly: only prints what the packages would be built from ("cod-name-db@<commit>
# hash-slinger@<commit> base@<asset update time> names@<tree>"), the manifest's packages.sources, which tells
# whether a rebuild would change anything.
param(
    [Parameter(Mandatory)] [string] $Repo,
    [string] $Exe,
    [string] $Out = 'pkg',
    [switch] $SourcesOnly
)
$ErrorActionPreference = 'Stop'

function Sources {
    $nameDb = gh api repos/echo000/cod-name-db/commits/main --jq .sha
    if ($LASTEXITCODE -ne 0 -or -not $nameDb) { throw 'cod-name-db: no commit for main' }
    $slinger = gh api repos/KingslayerKyle/hash-slinging-slasher/commits/main --jq .sha
    if ($LASTEXITCODE -ne 0 -or -not $slinger) { throw 'hash-slinging-slasher: no commit for main' }
    $base = gh release view hash-packages --repo $Repo --json assets --jq '.assets[] | select(.name == "package_index.zip") | .updatedAt' 2>$null
    if ($LASTEXITCODE -ne 0 -or -not $base) { $base = 'none'; $global:LASTEXITCODE = 0 }
    # the repository's own names (tools/hash-names): their tree, so a change to them rebuilds
    $local = git -C $PSScriptRoot rev-parse "HEAD:tools/hash-names" 2>$null
    if ($LASTEXITCODE -ne 0 -or -not $local) { $local = 'none'; $global:LASTEXITCODE = 0 }
    "cod-name-db@$nameDb hash-slinger@$slinger base@$base names@$local"
}

if ($SourcesOnly) { Sources; exit 0 }

$sources = Sources
New-Item -ItemType Directory -Force $Out, base | Out-Null
gh release download hash-packages --repo $Repo --pattern package_index.zip --dir base --clobber 2>$null
if ($LASTEXITCODE -eq 0) { Expand-Archive base/package_index.zip -DestinationPath $Out -Force }
else { Write-Warning "no hash-packages base release: cod-name-db's CSVs only"; $global:LASTEXITCODE = 0 }
$p = Start-Process $Exe -ArgumentList 'update-name-db', '--name-db-dir', (Resolve-Path $Out).Path, '--report', "$PWD/name-db.txt" -Wait -PassThru
Get-Content name-db.txt | Write-Host
if ($p.ExitCode -gt 1) { throw "update-name-db failed ($($p.ExitCode))" }
# names found for this repository (tools/hash-names/<package stem>/*.csv, "hash,name" lines, each
# name checked against its key when found: see tools/hash-names/README.txt), merged over the rest
$names = Join-Path $PSScriptRoot '../../tools/hash-names'
if (Test-Path $names) {
    foreach ($dir in Get-ChildItem $names -Directory) {
        foreach ($csv in Get-ChildItem $dir.FullName -Filter *.csv) {
            $p = Start-Process $Exe -ArgumentList 'import-hash-csv', $csv.FullName, '--import-hash-name', $dir.Name, '--name-db-dir', (Resolve-Path $Out).Path, '--report', "$PWD/hash-csv.txt" -Wait -PassThru
            Get-Content hash-csv.txt | Write-Host
            if ($p.ExitCode -ne 0) { throw "import-hash-csv $($csv.Name) failed ($($p.ExitCode))" }
        }
    }
}
# hash-slinging-slasher's name lists only (it also holds captures), at the commit Sources named
$commit = ($sources -split ' ' | Where-Object { $_ -like 'hash-slinger@*' }) -replace '^hash-slinger@', ''
git clone --quiet --filter=blob:none --no-checkout https://github.com/KingslayerKyle/hash-slinging-slasher.git slinger
if ($LASTEXITCODE -ne 0) { throw 'hash-slinging-slasher: clone failed' }
git -C slinger sparse-checkout set all_names submissions
git -C slinger checkout --quiet $commit
if ($LASTEXITCODE -ne 0) { throw "hash-slinging-slasher: checkout of $commit failed" }
$p = Start-Process $Exe -ArgumentList 'import-hash-slinger', (Resolve-Path slinger).Path, '--name-db-dir', (Resolve-Path $Out).Path, '--report', "$PWD/hash-slinger.txt" -Wait -PassThru
Get-Content hash-slinger.txt | Where-Object { $_ -notlike 'count=*' } | Write-Host
if ($p.ExitCode -ne 0) { throw "import-hash-slinger failed ($($p.ExitCode))" }
# the updater stamps its own hash-packages.json, a base's copy would be stale
Remove-Item "$Out/hash-packages.json" -ErrorAction SilentlyContinue
$sources
