<#
.SYNOPSIS
  Publishes a DjehutiCAD release from a locally staged build: creates the tag and GitHub release with a ZIP asset.
  The website webhook then lists it automatically. This is the manual path; the tag-triggered workflow
  (.github/workflows/release.yml) is the automated one and produces the same tag and asset naming.

.PARAMETER Version
  x.y.z, optionally with a channel: 0.1.0, 0.1.0-beta, 1.0.0-rc.1.

.PARAMETER StageDir
  A folder holding exactly what should ship (exe, DLLs, Resources, notices). It is zipped as <tag>.zip.

.PARAMETER Target
  The commit-ish to tag (default: main).

.NOTES
  Same channel rules as Djehuti Station: an explicit -channel marks a prerelease; 0.0-0.4 is alpha, 0.5+ is beta
  (both prerelease); 1.0.0 and up with no channel is stable. See docs/WEBSITE_PUBLISHING.md.
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory)] [string]$Version,
    [Parameter(Mandatory)] [string]$StageDir,
    [string]$Notes = 'DjehutiCAD release.',
    [string]$Target = 'main',
    [string]$Repo = 'wwestlake/DjehutiCAD',
    [string]$ProductSlug = 'djehuti-cad',
    [string]$TagPrefix = 'djehuti-cad-v',
    [string]$DisplayName = 'DjehutiCAD'
)
$ErrorActionPreference = 'Stop'
if ($Version -notmatch '^(?<v>\d+\.\d+\.\d+)(?:-(?<channel>[0-9A-Za-z.-]+))?$') { throw "Version '$Version' must look like 1.2.3 or 1.2.3-beta." }
$versionText = $Matches.v; $channel = $Matches.channel
$prerelease = $false
if ($channel) { $prerelease = $true }
else {
    $p = $versionText.Split('.'); if ([int]$p[0] -eq 0) { $prerelease = $true; $channel = if ([int]$p[1] -lt 5) { 'alpha' } else { 'beta' } }
}
$suffix = if ($channel) { " ($channel)" } else { '' }
$tag = "$TagPrefix$Version"
if (-not (Test-Path $StageDir -PathType Container) -or -not (Get-ChildItem $StageDir -Recurse -File)) { throw "StageDir '$StageDir' is missing or empty." }
if (-not (Get-ChildItem $StageDir -Recurse -File -Filter *.exe)) { throw 'StageDir contains no .exe.' }
$ErrorActionPreference = 'Continue'
gh release view $tag --repo $Repo *> $null
$exists = ($LASTEXITCODE -eq 0)
$ErrorActionPreference = 'Stop'
if ($exists) { throw "Release $tag already exists. Use Resync-Website.ps1 to refresh the website copy." }

$zip = Join-Path ([System.IO.Path]::GetTempPath()) "$tag.zip"
if (Test-Path $zip) { Remove-Item $zip -Force }
Compress-Archive -Path (Join-Path $StageDir '*') -DestinationPath $zip -Force
Write-Host ("Packaged {0} ({1:N1} MB)" -f $zip, ((Get-Item $zip).Length / 1MB))

$args = @('release', 'create', $tag, $zip, '--repo', $Repo, '--target', $Target, '--title', "$DisplayName $Version$suffix", '--notes', $Notes)
if ($prerelease) { $args += '--prerelease' }
& gh @args
if ($LASTEXITCODE -ne 0) { throw 'gh release create failed.' }

Write-Host 'Waiting for the website...'
for ($i = 0; $i -lt 12; $i++) {
    Start-Sleep -Seconds 5
    $site = Invoke-RestMethod "https://lagdaemon.com/djehuti/api/products/$ProductSlug/releases"
    $listed = $site.releases | Where-Object { $_.tagName -eq $tag }
    if ($listed -and ($listed.assets | Where-Object { $_.name -eq "$tag.zip" })) { Write-Host "Published: $tag is listed on the website with $tag.zip."; return }
}
throw "$tag was created on GitHub but is not on the website after 60 s. Run scripts/publishing/Resync-Website.ps1 -Tag $tag and see docs/WEBSITE_PUBLISHING.md (troubleshooting)."
