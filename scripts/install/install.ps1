# Install ulsp on Windows from a GitHub release into a directory you own. No admin.
#
#   irm https://github.com/developerz-ai/universal-lsp/releases/latest/download/install.ps1 | iex
#   .\install.ps1 [-Version vX.Y.Z] [-Prefix DIR] [-BaseUrl URL] [-AddToPath]
#
# -Version    a release tag (default: the latest release)
# -Prefix     installs <Prefix>\bin\ulsp.exe (default: %LOCALAPPDATA%\Programs\ulsp)
# -BaseUrl    where releases live (default: the GitHub releases page; env
#             ULSP_INSTALL_BASE_URL does the same)
# -AddToPath  append <Prefix>\bin to the user PATH; without it, a hint is printed
#
# Downloads ulsp-windows-x64.zip (the same binary as the .tar.gz, zipped because
# Expand-Archive, Scoop and winget all read zip natively) and SHA256SUMS, refuses
# unless the zip's sha256 matches its line, then copies the binary beside the
# target and renames it over, so an interrupted install never leaves half a file.
[CmdletBinding()]
param(
  [string]$Version = '',
  [string]$Prefix = (Join-Path $env:LOCALAPPDATA 'Programs\ulsp'),
  [string]$BaseUrl = $(if ($env:ULSP_INSTALL_BASE_URL) { $env:ULSP_INSTALL_BASE_URL } else { 'https://github.com/developerz-ai/universal-lsp/releases' }),
  [switch]$AddToPath
)
$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'

if (-not [Environment]::Is64BitOperatingSystem -or $env:PROCESSOR_ARCHITECTURE -eq 'ARM64') {
  throw "install.ps1: releases exist for windows-x64 only; this machine is $env:PROCESSOR_ARCHITECTURE"
}

$asset = 'ulsp-windows-x64.zip'
$BaseUrl = $BaseUrl.TrimEnd('/')
if ($Version -eq '') {
  $url = "$BaseUrl/latest/download"
} else {
  if (-not $Version.StartsWith('v')) { $Version = "v$Version" }
  $url = "$BaseUrl/download/$Version"
}

$tmp = Join-Path ([IO.Path]::GetTempPath()) ("ulsp-install-" + [Guid]::NewGuid())
New-Item -ItemType Directory -Path $tmp | Out-Null
try {
  Write-Host "install.ps1: downloading $asset ($(if ($Version) { $Version } else { 'latest' })) from $url"
  Invoke-WebRequest -UseBasicParsing -Uri "$url/$asset" -OutFile (Join-Path $tmp $asset)
  Invoke-WebRequest -UseBasicParsing -Uri "$url/SHA256SUMS" -OutFile (Join-Path $tmp 'SHA256SUMS')

  $expected = $null
  foreach ($line in Get-Content (Join-Path $tmp 'SHA256SUMS')) {
    $fields = $line -split '\s+', 2
    if ($fields.Count -eq 2 -and $fields[1].TrimStart('*') -eq $asset) { $expected = $fields[0].ToLower(); break }
  }
  if (-not $expected) { throw "install.ps1: SHA256SUMS has no line for $asset; refusing to install" }
  $actual = (Get-FileHash -Algorithm SHA256 -Path (Join-Path $tmp $asset)).Hash.ToLower()
  if ($expected -ne $actual) {
    throw "install.ps1: checksum mismatch for ${asset}: SHA256SUMS says $expected, the download is $actual; refusing to install"
  }

  Expand-Archive -Path (Join-Path $tmp $asset) -DestinationPath (Join-Path $tmp 'x')
  $exe = Join-Path $tmp 'x\ulsp-windows-x64\bin\ulsp.exe'
  if (-not (Test-Path $exe) -or (Get-Item $exe).Length -eq 0) {
    throw "install.ps1: $asset holds no ulsp-windows-x64\bin\ulsp.exe; the release is malformed"
  }

  $bin = Join-Path $Prefix 'bin'
  New-Item -ItemType Directory -Force -Path $bin | Out-Null
  $staged = Join-Path $bin '.ulsp.new.exe'
  Copy-Item -Force $exe $staged
  Move-Item -Force $staged (Join-Path $bin 'ulsp.exe')
} finally {
  Remove-Item -Recurse -Force $tmp -ErrorAction SilentlyContinue
}

$installed = & (Join-Path $bin 'ulsp.exe') --version
Write-Host "install.ps1: installed $installed to $bin\ulsp.exe"

$userPath = [string][Environment]::GetEnvironmentVariable('Path', 'User')
$onPath = ($userPath -split ';') -contains $bin
if (-not $onPath -and $AddToPath) {
  [Environment]::SetEnvironmentVariable('Path', (($userPath.TrimEnd(';'), $bin) -join ';').TrimStart(';'), 'User')
  Write-Host "install.ps1: added $bin to your user PATH; open a new terminal to use ulsp"
} elseif (-not $onPath) {
  Write-Host "install.ps1: $bin is not on your PATH; re-run with -AddToPath, or add it yourself"
}
