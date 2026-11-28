param([string]$GameArguments)

$ErrorActionPreference = 'Stop'
$gameRoot = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..\..'))
$exe = Join-Path $gameRoot 'Subnautica2\Binaries\Win64\Subnautica2-Win64-Test.exe'
$loader = Join-Path $PSScriptRoot 'Build\LoadReflections.exe'

if (!(Test-Path -LiteralPath $exe -PathType Leaf)) {
    throw 'Copy Launch-NRD.cmd and the Modding folder into the Subnautica 2 install directory.'
}
if (!(Test-Path -LiteralPath $loader -PathType Leaf)) {
    throw 'The NRD loader is missing from Modding\NRD\Build. Install the complete NRD runtime.'
}
if (Get-Process 'Subnautica2-Win64-Test' -ErrorAction SilentlyContinue) {
    throw 'Close Subnautica 2 before using Launch-NRD.cmd.'
}
if ($GameArguments -match '(?i)(?:^|\s)-ExecCmds=') {
    throw 'Launch-NRD sets -ExecCmds for the reflection compute queue. Enter other console commands in-game.'
}

# NRD records on the graphics queue. Keep Lumen reflection work on that queue for this session.
$arguments = '-d3d12 -ExecCmds="r.Lumen.Reflections.AsyncCompute 0"'
if ($GameArguments) { $arguments += ' ' + $GameArguments }
$game = Start-Process -FilePath $exe -ArgumentList $arguments -WorkingDirectory $gameRoot -PassThru
try {
    & $loader "$($game.Id)"
    if ($LASTEXITCODE -ne 0) {
        throw 'The NRD bridge could not attach. See the loader error above.'
    }
} finally {
    $game.Dispose()
}
