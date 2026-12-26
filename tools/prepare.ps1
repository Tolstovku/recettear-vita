# Makes the game data for the Vita from your own copy of Recettear.
# For Windows 10 and 11. Works with Windows' own PowerShell 5.1. prepare.bat starts it.
# This script only looks for Python and offers to install it. The work is done by tools/prepare.py.
param(
    [Parameter(Position = 0)][string]$Game,
    [string]$Install,
    [switch]$NoMovie,
    [switch]$Help,
    [switch]$Yes,
    [Parameter(ValueFromRemainingArguments = $true)][string[]]$Rest
)
$ErrorActionPreference = 'Continue'
. (Join-Path $PSScriptRoot 'python.ps1')

$arguments = @()
if ($Game) {
    # A path that ends with \ and a quote arrives with that quote.
    $Game = $Game.Trim().TrimEnd('"')
    if ($Game.Length -gt 3) { $Game = $Game.TrimEnd('\', '/') }
    $arguments += $Game
}
if ($Install) { $arguments += @('--install', $Install) }
if ($NoMovie) { $arguments += '--no-movie' }
if ($Yes) { $arguments += '--yes' }
if ($Help) { $arguments += '--help' }
if ($Rest) { $arguments += $Rest }

& $python[0] @first -B (Join-Path $PSScriptRoot 'prepare.py') @arguments
exit $LASTEXITCODE
