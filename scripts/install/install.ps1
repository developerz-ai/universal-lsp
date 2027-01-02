# Install ulsp on Windows from a GitHub release into a directory you own. No admin.
#
#   irm https://github.com/developerz-ai/universal-lsp/releases/latest/download/install.ps1 | iex
#   .\install.ps1 [-Version vX.Y.Z] [-Prefix DIR] [-BaseUrl URL] [-AddToPath]
#
# -Version    a release tag (default: the latest release)
# -Prefix     installs <Prefix>\bin\ulsp.exe (default: %LOCALAPPDATA%\Programs\ulsp)
# -BaseUrl    where releases live (default: the GitHub releases page; env
#             ULSP_INSTALL_BASE_URL does the same)
# -AddToPath  append <Prefix>\bin to the user PATH; without it, a hint is printed. Not one that PATH
#             would read as another directory, for a % or a ; in it: that is said, and PATH stays
#
# Downloads ulsp-windows-x64.zip (the same binary as the .tar.gz, zipped because
# Expand-Archive, Scoop and winget all read zip natively) and SHA256SUMS, refuses
# unless the zip's sha256 matches its line, then copies the binary beside the target,
# has it print its version there and renames it over, so neither an interrupted install
# nor a machine too old for the release costs you the one that works.
# The release signature is not checked here: the zip and its sums come from one place,
# over TLS. Every update checks it from then on; SECURITY.md says how to by hand.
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

$staged = $null # `irm | iex` runs in your session, which may have one of its own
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
  # A name of its own: two installs at once must not write into one file.
  $staged = Join-Path $bin ('.ulsp.install-' + [Guid]::NewGuid() + '.exe')
  Copy-Item -Force $exe $staged
  # Before the rename: a binary this machine cannot run must not replace one that works.
  $installed = & $staged --version
  if ($LASTEXITCODE -ne 0 -or -not $installed) {
    $why = 'exit {0} (0x{0:X8})' -f $LASTEXITCODE
    if ($LASTEXITCODE -eq 0xC000001D) { $why += ': this CPU lacks x86-64-v2' }
    throw "install.ps1: the downloaded ulsp does not run here, $why; nothing in $bin was changed"
  }
  Move-Item -Force $staged (Join-Path $bin 'ulsp.exe')
} finally {
  if ($staged) { Remove-Item -Force $staged -ErrorAction SilentlyContinue }
  Remove-Item -Recurse -Force $tmp -ErrorAction SilentlyContinue
}
Write-Host "install.ps1: installed $installed to $bin\ulsp.exe"

# As it is written, `%USERPROFILE%\bin` and all, and written back as the kind it was. [Environment]
# gives it expanded and writes plain text: every %VAR% in it would be gone for good.
$userPath = ''
$kind = 'ExpandString'
$registry = 'HKCU:\Environment'
$kept = @() # where a session's variables come from: the user's, which win, and the machine's
if ($env:OS -eq 'Windows_NT') {
  $key = Get-Item -LiteralPath $registry
  $kept = $key, (Get-Item -LiteralPath 'HKLM:\SYSTEM\CurrentControlSet\Control\Session Manager\Environment')
  $userPath = [string]$key.GetValue('Path', '', 'DoNotExpandEnvironmentNames')
  if ($key.GetValueNames() -contains 'Path') { $kind = [string]$key.GetValueKind('Path') }
}
# What a %VAR% is in a terminal opened from now on. This one has those of when it was opened, and some that
# nobody else has, so it is asked only for what Windows makes anew for each session.
$made = 'ALLUSERSPROFILE', 'APPDATA', 'CommonProgramFiles', 'CommonProgramFiles(x86)', 'CommonProgramW6432',
  'COMPUTERNAME', 'HOMEDRIVE', 'HOMEPATH', 'LOCALAPPDATA', 'ProgramData', 'ProgramFiles', 'ProgramFiles(x86)',
  'ProgramW6432', 'PUBLIC', 'SystemDrive', 'SystemRoot', 'USERDOMAIN', 'USERNAME', 'USERPROFILE'
$valueOf = {
  param([string]$name, [string[]]$inside)
  if ($inside -contains $name) { return } # it names itself: left as it is written
  foreach ($key in $kept) {
    if ($key.GetValueNames() -notcontains $name) { continue }
    $value = [string]$key.GetValue($name, '', 'DoNotExpandEnvironmentNames')
    if ([string]$key.GetValueKind($name) -ne 'ExpandString') { return $value }
    return & $expanded $value ($inside + $name)
  }
  if ($made -contains $name) { return [Environment]::GetEnvironmentVariable($name) }
}
$expanded = {
  param([string]$text, [string[]]$inside = @('Path'))
  $parts = $text -split '%'
  $said = $parts[0]
  for ($i = 1; $i -lt $parts.Count; $i++) {
    # A % that nothing closes, or around a name that nobody has, is one in the text.
    $value = if ($i + 1 -lt $parts.Count) { & $valueOf $parts[$i] $inside }
    $said += if ($null -eq $value) { '%' + $parts[$i] } else { $value + $parts[++$i] }
  }
  $said
}
# The directories Windows finds in a PATH. It expands a %VAR% in one of that kind alone: in one of plain
# text it is a directory nobody has.
$directories = {
  param([string]$path)
  # All of it, and then its parts: one %VAR% may hold several.
  if ($kind -eq 'ExpandString') { $path = & $expanded $path }
  $path -split ';'
}
$onPath = (& $directories $userPath) -contains $bin
# A % or a ; may be in the name of a directory. PATH has no way to say that it is.
$asEntry = @(& $directories $bin)
$fits = $asEntry.Count -eq 1 -and $asEntry[0] -eq $bin
if (-not $onPath -and -not $fits) {
  Write-Warning "install.ps1: $bin is not on your PATH and was not added: Windows would look in $($asEntry -join ' and in ') instead; run this again with a -Prefix that has no % or ; in it"
} elseif (-not $onPath -and $AddToPath) {
  $added = (($userPath.TrimEnd(';'), $bin) -join ';').TrimStart(';')
  Set-ItemProperty -LiteralPath $registry -Name Path -Value $added -Type $kind
  # Removes nothing, and tells what runs, as every change made through it does, to read them again.
  [Environment]::SetEnvironmentVariable('ulsp-install-' + [Guid]::NewGuid(), [NullString]::Value, 'User')
  Write-Host "install.ps1: added $bin to your user PATH; open a new terminal to use ulsp"
} elseif (-not $onPath) {
  Write-Host "install.ps1: $bin is not on your PATH; re-run with -AddToPath, or add it yourself"
}
# Another ulsp (npm's, Scoop's) may be found before this one: -AddToPath puts $bin last.
$ulsp = Join-Path $bin 'ulsp.exe'
$first = Get-Command ulsp -CommandType Application, ExternalScript -ErrorAction SilentlyContinue | Select-Object -First 1
if ($first -and $first.Source -ne $ulsp) {
  Write-Warning "install.ps1: 'ulsp' runs $($first.Source), which is before $ulsp on PATH; remove it, or put $bin first"
} elseif ($onPath -or ($AddToPath -and $fits)) {
  $ulsp = 'ulsp'
}
# Asked, not assumed: an older release does not, nor does one held at a version.
$status = & (Join-Path $bin 'ulsp.exe') daemon status
if ($status -match '^updates: automatic') {
  Write-Host "install.ps1: it keeps itself up to date; to stay on $installed instead: $ulsp update --auto off"
}
Write-Host "install.ps1: next, tell your agent about it: $ulsp install --client claude ($ulsp install --help lists the others)"
Write-Host "install.ps1: then, in a repository: $ulsp init"
