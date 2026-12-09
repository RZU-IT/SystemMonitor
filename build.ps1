$ErrorActionPreference = 'Stop'
$compiler = (Get-Command gcc -ErrorAction Stop).Source
$resources = (Get-Command windres -ErrorAction Stop).Source
$output = Join-Path $PSScriptRoot 'dist'
New-Item -ItemType Directory -Force $output | Out-Null
Push-Location (Join-Path $PSScriptRoot 'script')
try {
    & $resources app.rc -O coff -o "$output\app.res"
    if ($LASTEXITCODE -ne 0) { throw 'Resource compilation failed.' }
    & $compiler -std=c17 -O2 -municode -mwindows -Wall -Wextra -o "$output\CoreView.exe" rzu_system_monitor.c "$output\app.res" -lole32 -loleaut32 -lwbemuuid -ladvapi32 -ldwmapi -lshell32 -static
    if ($LASTEXITCODE -ne 0) { throw 'Compilation failed.' }
    Write-Output "$output\CoreView.exe"
} finally {
    Pop-Location
}
