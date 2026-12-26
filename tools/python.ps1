# Finds Python on Windows and offers to install it. The start scripts load this file.
# It sets $python (the program) and $first (its first arguments).

# Programs that were installed a moment ago are not in the PATH of an old window yet.
function Update-Path {
    foreach ($scope in 'Machine', 'User') {
        $more = [Environment]::GetEnvironmentVariable('Path', $scope)
        if ($more) { $env:PATH = $env:PATH + [IO.Path]::PathSeparator + $more }
    }
}
Update-Path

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
