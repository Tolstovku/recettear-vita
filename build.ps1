# For developers: builds the program from the source code and makes the game data.
# To play you only need the finished VPK and prepare.bat.
# For Windows 10 and 11, no WSL needed. Works with Windows' own PowerShell 5.1.
#
#   build.bat "C:\path\to\Recettear"
#   build.bat -Help
#
# This script only looks for Python and offers to install it. The work is done by tools/build.py.
# With -Setup (setup.bat uses it) it starts tools/setup.py, which only installs the build tools.
param(
    [Parameter(Position = 0)][string]$Game,
    [string]$Install,
    [switch]$VpkOnly,
    [switch]$NoMovie,
    [string]$Jobs,
    [switch]$Help,
    [switch]$Yes,
    [switch]$Setup,
    [Parameter(ValueFromRemainingArguments = $true)][string[]]$Rest
)
$ErrorActionPreference = 'Continue'

# $IsWindows does not exist in PowerShell 5.1, so it is compared with $false here.
if ($IsWindows -eq $false -and $env:OPENRECET_TEST_WINDOWS -ne '1') {
    Write-Host 'ERROR: this script is for Windows. On macOS and Linux use ./build.sh'
    exit 1
}

$tools = Join-Path $PSScriptRoot 'tools'
. (Join-Path $tools 'python.ps1')
if (-not $env:VITASDK) {
    foreach ($scope in 'User', 'Machine') {
        $sdk = [Environment]::GetEnvironmentVariable('VITASDK', $scope)
        if ($sdk) { $env:VITASDK = $sdk; break }
    }
}

if ($Setup) {
    $arguments = @()
    if ($NoMovie) { $arguments += '--no-movie' }
    if ($Yes) { $arguments += '--yes' }
    if ($Help) { $arguments += '--help' }
    & $python[0] @first -B (Join-Path $tools 'setup.py') @arguments
    exit $LASTEXITCODE
}

$arguments = @()
if ($Game) {
    # A path that ends with \ and a quote arrives with that quote.
    $Game = $Game.Trim().TrimEnd('"')
    if ($Game.Length -gt 3) { $Game = $Game.TrimEnd('\', '/') }
    $arguments += $Game
}
if ($Install) { $arguments += @('--install', $Install) }
if ($VpkOnly) { $arguments += '--vpk-only' }
if ($NoMovie) { $arguments += '--no-movie' }
if ($Jobs) { $arguments += @('--jobs', $Jobs) }
if ($Yes) { $arguments += '--yes' }
if ($Help) { $arguments += '--help' }
if ($Rest) { $arguments += $Rest }

& $python[0] @first -B (Join-Path $tools 'build.py') @arguments
exit $LASTEXITCODE
