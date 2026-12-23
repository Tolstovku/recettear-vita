# One command from your own copy of Recettear to everything the PS Vita needs.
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
    [switch]$DataOnly,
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

# Programs that were installed a moment ago are not in the PATH of an old window yet.
function Update-Path {
    foreach ($scope in 'Machine', 'User') {
        $more = [Environment]::GetEnvironmentVariable('Path', $scope)
        if ($more) { $env:PATH = $env:PATH + [IO.Path]::PathSeparator + $more }
    }
}
Update-Path
if (-not $env:VITASDK) {
    foreach ($scope in 'User', 'Machine') {
        $sdk = [Environment]::GetEnvironmentVariable('VITASDK', $scope)
        if ($sdk) { $env:VITASDK = $sdk; break }
    }
}

# Windows has a "python" that only opens the Microsoft Store, so each one must prove that it works.
function Test-Python([string]$Program, [string[]]$First) {
    if (-not (Get-Command $Program -CommandType Application -ErrorAction SilentlyContinue)) { return $false }
    $code = "import sys; print('works' if sys.version_info >= (3, 9) else 'old')"
    try { $answer = & $Program @First -c $code 2>$null } catch { return $false }
    return (("$answer").Trim() -eq 'works')
}

# The command that starts Python, as a list, or nothing.
function Find-Python {
    if (Test-Python 'py' @('-3')) { return @('py', '-3') }
    $names = @('python', 'python3')
    foreach ($pattern in "$env:LOCALAPPDATA\Programs\Python\Python3*\python.exe", "$env:ProgramFiles\Python3*\python.exe") {
        $names += @(Get-ChildItem -Path $pattern -ErrorAction SilentlyContinue | ForEach-Object { $_.FullName })
    }
    foreach ($name in $names) {
        if (Test-Python $name @()) { return @($name) }
    }
}

$python = @(Find-Python)
if (-not $python -and (Get-Command winget -ErrorAction SilentlyContinue)) {
    $answer = 'y'
    if (-not $Yes) { $answer = Read-Host 'Python is missing. It is needed first. Install it now? [y/N]' }
    if ($answer -match '^\s*(y|yes)\s*$') {
        & winget install -e --id Python.Python.3.13 --source winget | Out-Host
        Update-Path
        $python = @(Find-Python)
    }
}
if (-not $python) {
    Write-Host 'ERROR: Python 3.9 or newer is missing.'
    Write-Host 'Get it from https://www.python.org/downloads/windows/ and start this again.'
    exit 1
}
$first = @($python | Select-Object -Skip 1)
$tools = Join-Path $PSScriptRoot 'tools'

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
if ($DataOnly) { $arguments += '--data-only' }
if ($NoMovie) { $arguments += '--no-movie' }
if ($Jobs) { $arguments += @('--jobs', $Jobs) }
if ($Yes) { $arguments += '--yes' }
if ($Help) { $arguments += '--help' }
if ($Rest) { $arguments += $Rest }

& $python[0] @first -B (Join-Path $tools 'build.py') @arguments
exit $LASTEXITCODE
