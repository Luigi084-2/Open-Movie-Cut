# Creates the Ed25519 key that signs updates. Run once, from the repository.
# The private key stays on this computer, outside the repository.
$ErrorActionPreference = 'Stop'
$ssl = "$env:ProgramFiles\Git\usr\bin\openssl.exe"
if (-not (Test-Path $ssl)) { $ssl = "$env:ProgramFiles\Git\mingw64\bin\openssl.exe" }
if (-not (Test-Path $ssl)) { throw 'openssl.exe not found: install Git for Windows.' }
$key = Join-Path $HOME 'open-movie-cut-update-key.pem'
$repo = Split-Path $PSScriptRoot -Parent
if (Test-Path $key) { Write-Host "Existing key reused: $key" } else { & $ssl genpkey -algorithm ed25519 -out $key }
$der = Join-Path $env:TEMP 'omc-pub.der'
& $ssl pkey -in $key -pubout -outform DER -out $der
$bytes = [IO.File]::ReadAllBytes($der)
$hex = -join ($bytes[($bytes.Length - 32)..($bytes.Length - 1)] | ForEach-Object { $_.ToString('x2') })
Remove-Item $der
[IO.File]::WriteAllText((Join-Path $repo 'packaging\update_public_key.txt'), "$hex`n")
Get-Content $key -Raw | Set-Clipboard
Write-Host "Public key written to packaging\update_public_key.txt"
Write-Host "Private key copied to the clipboard: paste it in the GitHub secret UPDATE_SIGNING_KEY."
Write-Host "Keep a safe copy of $key : without it, installed copies can no longer be updated."
