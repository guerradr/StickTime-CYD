# Upload this repository to GitHub with a fine-grained personal access token.
#
#   .\tools\github_upload.ps1 -Repo StickTime-CYD
#   .\tools\github_upload.ps1 -Repo StickTime-CYD -Private
#
# The token is read from secrets\github-token.txt (ignored by git). The script:
#   1. refuses to run if the token file is not ignored;
#   2. checks the token and resolves your login;
#   3. creates the repository if it does not exist;
#   4. commits everything that is not ignored and pushes to main.
#
# It never writes the token into .git/config: the push URL is only used for that one command.
param(
    [string]$Repo = 'StickTime-CYD',
    [string]$TokenFile = 'secrets\github-token.txt',
    [string]$Description = 'StickTime (colour edition) on the dual-USB Cheap Yellow Display',
    [switch]$Private
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
Set-Location $root

if (-not (Test-Path $TokenFile)) {
    throw "No token file at '$TokenFile'. See secrets\README.md."
}
$raw = Get-Content $TokenFile -Raw
# ignore the comment lines and find the token itself, whatever the file looks like
$m = [regex]::Match($raw, '(gh[pousr]_[A-Za-z0-9]{20,}|github_pat_[A-Za-z0-9_]{20,})')
if (-not $m.Success) {
    throw "No GitHub token found in '$TokenFile'. Paste it on its own line (see secrets/README.md)."
}
$token = $m.Value

if (-not (Test-Path .git)) {
    git init | Out-Null
    if ($LASTEXITCODE -ne 0) { throw 'git init failed' }
}
git check-ignore -q $TokenFile
if ($LASTEXITCODE -ne 0) {
    throw "'$TokenFile' is NOT ignored by git - refusing to continue. Fix .gitignore first."
}

$headers = @{
    Authorization = "Bearer $token"
    Accept        = 'application/vnd.github+json'
    'User-Agent'  = 'sticktime-cyd'
}

Write-Host 'Checking the token...'
$user = Invoke-RestMethod -Uri 'https://api.github.com/user' -Headers $headers
$owner = $user.login
Write-Host "GitHub user: $owner"

$repoUrl = "https://api.github.com/repos/$owner/$Repo"
$exists = $true
try {
    Invoke-RestMethod -Uri $repoUrl -Headers $headers | Out-Null
} catch {
    $exists = $false
}
if (-not $exists) {
    Write-Host "Creating $owner/$Repo ..."
    $body = @{
        name        = $Repo
        private     = [bool]$Private
        description = $Description
    } | ConvertTo-Json
    Invoke-RestMethod -Method Post -Uri 'https://api.github.com/user/repos' -Headers $headers `
        -Body $body -ContentType 'application/json' | Out-Null
}

Write-Host 'Staging files...'
git add -A
if ($LASTEXITCODE -ne 0) { throw 'git add failed' }

git -c user.name="$owner" -c user.email="$owner@users.noreply.github.com" commit -m 'StickTime on the CYD'
if ($LASTEXITCODE -ne 0) { Write-Host 'Nothing new to commit.' }

git branch -M main
Write-Host "Pushing to $owner/$Repo ..."
git push "https://x-access-token:$token@github.com/$owner/$Repo.git" main
if ($LASTEXITCODE -ne 0) { throw 'git push failed' }

$remotes = @(git remote)
if ($remotes -contains 'origin') {
    git remote set-url origin "https://github.com/$owner/$Repo.git"
} else {
    git remote add origin "https://github.com/$owner/$Repo.git"
}
git fetch origin
git branch --set-upstream-to=origin/main main | Out-Null

Write-Host ''
Write-Host "Done: https://github.com/$owner/$Repo"
Write-Host 'Revoke the token when you no longer need it: https://github.com/settings/tokens'
