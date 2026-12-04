# Native Windows entry point using the installed MSYS2 UCRT64 toolchain.
param(
    [ValidateSet('deps','all','build','test','run')][string]$Mode = 'all',
    [string]$Msys2 = 'C:\msys64'
)
$ErrorActionPreference = 'Stop'
$Bash = Join-Path $Msys2 'usr\bin\bash.exe'
if (!(Test-Path -LiteralPath $Bash)) { throw 'Install MSYS2 first (https://www.msys2.org/), or specify -Msys2.' }
$env:MSYSTEM = 'UCRT64'
$env:CHERE_INVOKING = '1'
$env:MSYS2_PATH_TYPE = 'strict'
$env:WEBZY_WINDOWS_SCRIPT = Join-Path $PSScriptRoot 'dev-windows.sh'
& $Bash -lc 'exec bash "$(cygpath -u "$WEBZY_WINDOWS_SCRIPT")" "$1"' webzy $Mode
exit $LASTEXITCODE
