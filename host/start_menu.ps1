#requires -Version 7.3
# Open a WSLg window or run a test using private read-only camera inputs.
[CmdletBinding()]
param(
    [Parameter(Mandatory)] [string] $P0,
    [Parameter(Mandatory)] [string] $LI,
    [Parameter(Mandatory)] [string] $Poc,
    [Parameter(Mandatory)] [string] $Lab,
    [Parameter(Mandatory)] [string] $OutputPath,
    [string] $Distribution = 'Ubuntu-24.04-D',
    [string] $Dependencies = '-',
    [ValidateSet('full','stock','bad-hello','omit-hello')] [string] $Mode = 'full',
    [ValidateSet('Interactive','WindowTest','Sequence')] [string] $Run = 'Interactive',
    [ValidateRange(70,450)] [int] $HoldMs = 240,
    [ValidateScript({ $_ -eq 0 -or ($_ -ge 5 -and $_ -le 45) })] [int] $IdlePauseSec = 30,
    [switch] $Portrait,
    [switch] $Multi,
    [switch] $NoProbe
)
$ErrorActionPreference = 'Stop'
$PSNativeCommandArgumentPassing = 'Standard'
$root = Split-Path -Path $PSScriptRoot -Parent
$dest = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($OutputPath)
if (Test-Path -LiteralPath $dest) { throw 'Choose a new output directory for every cold boot.' }
if (-not (Test-Path -LiteralPath (Join-Path $root 'build/ui/manifest.json') -PathType Leaf)) {
    throw 'Missing UI build. See docs/native-menu.md.'
}
$inputs = foreach ($p in @($P0,$LI,$Poc)) {
    if (-not (Test-Path -LiteralPath $p -PathType Leaf)) { throw 'An external input file was not found.' }
    (Get-Item -LiteralPath $p).FullName
}
$flags = @('--mode', $Mode, '--hold-ms', "$HoldMs")
if ($Run -eq 'WindowTest') { $flags += '--window-test' }
if ($Run -eq 'Interactive') { $flags += @('--window', '--idle-pause', "$IdlePauseSec") }
if (-not $Portrait) { $flags += '--landscape' }
if ($Multi) { $flags += '--multi' }
if ($NoProbe) { $flags += '--no-observe' }
# Paths are positional parameters, never part of the shell program.
$script = @'
set -eu
umask 077
export PYTHONDONTWRITEBYTECODE=1
if [ "$1" != - ]; then
    export PYTHONPATH="$1/py"
    export PATH="$1/deps/usr/sbin:$1/deps/usr/bin:$PATH"
fi
lab=$2
test -x "$lab/qemu/build/qemu-system-aarch64" && test -x "$lab/scanout" ||
    { echo "Menu lab is incomplete. See docs/native-menu.md." >&2; exit 2; }
dst=$(wslpath -a -u "$3")
p0=$(wslpath -a -u "$4")
li=$(wslpath -a -u "$5")
poc=$(wslpath -a -u "$6")
shift 6
exec python3 -B -u emulation/native_menu.py --lab "$lab" --p0 "$p0" --li "$li" --poc "$poc" --out "$dst" "$@"
'@
$script = $script.Replace([string][char]13, '')
Write-Host "QEMU / Z5II C 1.20 / $Mode / $Run"
Write-Host "Capture directory  $dest"
if ($Run -eq 'Interactive') {
    if ($IdlePauseSec) { Write-Host "The VM pauses after $IdlePauseSec idle seconds. Your next switch resumes it." }
    Write-Host 'Wait for Ready. M opens MENU. Use arrows, Enter and Space. F12 saves an image. Ctrl+Q closes QEMU.'
}
& wsl.exe --distribution $Distribution --cd $root --exec bash -c $script fenestra $Dependencies $Lab $dest @inputs @flags
if ($LASTEXITCODE -ne 0) { throw "Menu session stopped with exit code $LASTEXITCODE." }
