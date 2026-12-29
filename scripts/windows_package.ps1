# Collects a build in a folder that runs on any PC, and packs it.
param([Parameter(Mandatory)][string]$Build, [Parameter(Mandatory)][string]$Name)
$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue' # there is no console over SSH
$root = Split-Path $PSScriptRoot
$folder = Join-Path $root "out\$Name"
if (Test-Path $folder) { Remove-Item -Recurse -Force $folder }
New-Item -ItemType Directory $folder | Out-Null
Get-ChildItem $Build | Where-Object { $_.Name -notmatch '^test_|\.(pdb|lib|exp|ilk)$|^Qt6Test' } | Copy-Item -Destination $folder -Recurse
Copy-Item (Join-Path $root 'README.md') $folder
Copy-Item (Join-Path $root 'third_party\miniaudio\LICENSE') (Join-Path $folder 'licenses\miniaudio.txt')
$redist = Get-ChildItem 'C:\Program Files\Microsoft Visual Studio\2022\*\VC\Redist\MSVC\*\x64\Microsoft.VC143.CRT' -Directory | Sort-Object FullName | Select-Object -Last 1
Copy-Item (Join-Path $redist.FullName '*.dll') $folder
$zip = Join-Path $root "out\$Name.zip"
if (Test-Path $zip) { Remove-Item $zip }
Compress-Archive -Path $folder -DestinationPath $zip
