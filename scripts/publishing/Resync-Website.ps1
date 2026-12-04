<#
.SYNOPSIS
  Manually re-sends a DjehutiCAD GitHub release to the LagDaemon website, exactly as the release webhook would.
  Use it to refresh the website's copy of a release (edited notes, replaced assets) or to repair a missed delivery,
  without a new tag, a new version, or a website deploy.

.PARAMETER Tag
  The release tag, e.g. djehuti-cad-v0.1.0. Default: the newest release.

.PARAMETER Remove
  Send an "unpublished" event instead, which removes the release from the website (GitHub is not touched).

.NOTES
  Needs: gh (authenticated), ssh + the webmaster PEM key, and network access to lagdaemon.com.
  The webhook secret is read from the website database over SSH, held in memory only, and never printed or written.
  See docs/WEBSITE_PUBLISHING.md.
#>
[CmdletBinding()]
param(
    [string]$Tag,
    [switch]$Remove,
    [string]$Repo = 'wwestlake/DjehutiCAD',
    [string]$ProductSlug = 'djehuti-cad',
    [string]$PemKey = 'D:\000 LLM Data System\.ssh\KwestKarz.pem',
    [string]$SshTarget = 'ubuntu@kwestkarz.com',
    [string]$WebhookUrl = 'https://lagdaemon.com/djehuti/api/webhooks/github/releases'
)
$ErrorActionPreference = 'Stop'
if ($ProductSlug -notmatch '^[a-z0-9-]+$') { throw 'Invalid product slug.' }
if (-not (Test-Path $PemKey)) { throw "PEM key not found at $PemKey (see docs/WEBSITE_PUBLISHING.md)." }

# 1. The release as GitHub has it.
if ($Tag) { $release = gh api "repos/$Repo/releases/tags/$Tag" | ConvertFrom-Json }
else      { $release = (gh api "repos/$Repo/releases?per_page=1" | ConvertFrom-Json) | Select-Object -First 1 }
if (-not $release) { throw 'No release found on GitHub.' }
$Tag = $release.tag_name
Write-Host "Release: $Tag ($($release.assets.Count) assets)"

# 2. The webhook secret for this product (memory only).
$sql = "select github_webhook_secret from products where slug='$ProductSlug';"   # slug is validated above; SQL goes over stdin to avoid shell quoting
$ErrorActionPreference = 'Continue'
$secret = (($sql | & ssh -i $PemKey -o ConnectTimeout=20 $SshTarget 'sudo -u postgres psql -d djehuti -At') | Out-String).Trim()
$ErrorActionPreference = 'Stop'
if ($secret.Length -lt 32) { throw "Could not read the webhook secret for product '$ProductSlug'." }

# 3. The same signed payload shape GitHub sends.
$owner, $name = $Repo.Split('/')
$action = if ($Remove) { 'unpublished' } else { 'edited' }
$payload = @{ action = $action; release = $release; repository = @{ name = $name; owner = @{ login = $owner } } } | ConvertTo-Json -Depth 30 -Compress
$bytes = [System.Text.Encoding]::UTF8.GetBytes($payload)
$hmac = New-Object System.Security.Cryptography.HMACSHA256 (, [System.Text.Encoding]::UTF8.GetBytes($secret))
$signature = 'sha256=' + (($hmac.ComputeHash($bytes) | ForEach-Object { $_.ToString('x2') }) -join '')
$secret = $null

$response = Invoke-WebRequest -Uri $WebhookUrl -Method Post -Body $bytes -ContentType 'application/json' -UseBasicParsing -Headers @{
    'X-Hub-Signature-256' = $signature; 'X-GitHub-Event' = 'release'; 'X-GitHub-Delivery' = [guid]::NewGuid().ToString() }
if ($response.StatusCode -ne 200) { throw "Webhook returned HTTP $($response.StatusCode)." }
Write-Host "Webhook accepted ($action)."

# 4. Verify what the website now shows.
Start-Sleep -Seconds 3
$site = Invoke-RestMethod "https://lagdaemon.com/djehuti/api/products/$ProductSlug/releases"
$listed = $site.releases | Where-Object { $_.tagName -eq $Tag }
if ($Remove) { if ($listed) { throw "$Tag is still listed." } else { Write-Host "$Tag removed from the website." } }
else {
    if (-not $listed) { throw "$Tag is not listed on the website." }
    Write-Host "Website lists $Tag with $($listed.assets.Count) asset(s):"
    $listed.assets | ForEach-Object { Write-Host "  $($_.name)  $($_.sizeBytes) bytes" }
}
