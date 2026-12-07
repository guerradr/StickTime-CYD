#Requires -Version 5.1
<#
.SYNOPSIS
    Builds the 32-bit EdgeTX-compatible luac and compiles the game to bytecode.

.DESCRIPTION
    Runbook section 3.1, wrapped in one command. The standard luac writes numbers in a
    format the ESP32 cannot read; this build uses EdgeTX's settings (LUA_32BITS,
    LUA_FLOORN2I, LUA_COMPAT_5_2) and the i386 target so the dump header carries the
    correct size bytes (4 4 4 4 4).

    Outputs:
      tools\luac-etx.exe        the compiler (32-bit, PC only)
      data\sticktime.luac       stripped blob embedded in the firmware
      data\sticktime-dbg.luac   unstripped blob for line numbers (about 200 KB more RAM)

.PARAMETER ZigPath
    Path to zig.exe. Defaults to $env:ZIG, then zig on PATH, then C:\tools\zig-*\zig.exe.

.PARAMETER SkipDebugBlob
    Only build the stripped blob.

.EXAMPLE
    .\tools\build_luac.ps1
    .\tools\build_luac.ps1 -ZigPath C:\tools\zig-x86_64-windows-0.13.0\zig.exe
#>
[CmdletBinding()]
param(
    [string]$ZigPath,
    [string]$LuaSrc = 'vendor\sticktime-pi\host\third_party\lua',
    [string]$LuacC  = 'tools\third_party\lua-5.3.6\luac.c',
    [string]$OutExe = 'tools\luac-etx.exe',
    [switch]$SkipDebugBlob
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
Set-Location $root

function Resolve-Zig {
    param([string]$Explicit)

    if ($Explicit) {
        if (Test-Path $Explicit) { return (Resolve-Path $Explicit).Path }
        throw "zig.exe not found at '$Explicit'."
    }
    if ($env:ZIG -and (Test-Path $env:ZIG)) { return (Resolve-Path $env:ZIG).Path }

    $cmd = Get-Command zig -ErrorAction SilentlyContinue
    if ($cmd) { return $cmd.Source }

    $found = Get-ChildItem 'C:\tools\zig-*\zig.exe' -ErrorAction SilentlyContinue |
             Sort-Object FullName -Descending | Select-Object -First 1
    if ($found) { return $found.FullName }

    throw @'
Zig was not found. Download zig-x86_64-windows from https://ziglang.org/download/,
unpack it (e.g. to C:\tools\zig-x86_64-windows), then rerun this script with
  -ZigPath C:\tools\zig-x86_64-windows\zig.exe
or put zig.exe on PATH / in $env:ZIG.
'@
}

# --- prerequisites ---------------------------------------------------------------

$luaDir = (Resolve-Path $LuaSrc).Path
if (-not (Test-Path $LuacC)) {
    throw "Missing '$LuacC'. Extract luac.c from the official Lua 5.3.6 tarball: https://www.lua.org/ftp/lua-5.3.6.tar.gz"
}

$sources = @(
    'lapi.c', 'lcode.c', 'lctype.c', 'ldebug.c', 'ldo.c', 'ldump.c', 'lfunc.c', 'lgc.c',
    'llex.c', 'lmem.c', 'lobject.c', 'lopcodes.c', 'lparser.c', 'lstate.c', 'lstring.c',
    'ltable.c', 'ltm.c', 'lundump.c', 'lvm.c', 'lzio.c', 'lauxlib.c', 'lbaselib.c',
    'lbitlib.c', 'lcorolib.c', 'ldblib.c', 'liolib.c', 'lmathlib.c', 'loslib.c',
    'lstrlib.c', 'ltablib.c', 'lutf8lib.c', 'loadlib.c', 'linit.c'
) | ForEach-Object { Join-Path $luaDir $_ }
$sources += (Resolve-Path $LuacC).Path

foreach ($file in $sources) {
    if (-not (Test-Path $file)) { throw "Missing Lua source: $file" }
}

$zig = Resolve-Zig -Explicit $ZigPath

# --- build the compiler ----------------------------------------------------------

New-Item -ItemType Directory -Force (Split-Path -Parent $OutExe) | Out-Null

Write-Host "zig:  $zig"
Write-Host "lua:  $luaDir"
Write-Host 'building tools\luac-etx.exe ...'

# The runbook says -target i386-windows-gnu; Zig 0.15+ dropped the "i386" alias, so
# x86-windows-gnu is used instead. Same 32-bit ILP32 target, same dump header.

& $zig cc -target x86-windows-gnu -O2 -std=gnu99 `
    -DLUA_32BITS -DLUA_FLOORN2I=1 -DLUA_COMPAT_5_2 `
    -I $luaDir -I (Split-Path -Parent $LuacC) `
    -o $OutExe @sources
if ($LASTEXITCODE -ne 0) { throw "zig cc failed (exit $LASTEXITCODE)." }

$version = (& $OutExe -v 2>&1) -join ' '
Write-Host "compiler: $version"

# --- compile the game ------------------------------------------------------------

$game = 'vendor\sticktime\sdcard\SCRIPTS\TOOLS\StickTime.lua'
if (-not (Test-Path $game)) {
    throw "Missing '$game'. Build it first: python vendor\sticktime\build.py"
}

New-Item -ItemType Directory -Force data | Out-Null

function New-Blob {
    param([string]$OutFile, [switch]$Strip)

    $luacArgs = @()
    if ($Strip) { $luacArgs += '-s' }
    $luacArgs += @('-o', $OutFile, $game)

    & $OutExe @luacArgs
    if ($LASTEXITCODE -ne 0) { throw "luac failed for $OutFile (exit $LASTEXITCODE)." }
}

function Test-Blob {
    param([string]$Path)

    $expected = [byte[]](0x1b, 0x4c, 0x75, 0x61, 0x53, 0x00, 0x19, 0x93,
                         0x0d, 0x0a, 0x1a, 0x0a, 0x04, 0x04, 0x04, 0x04, 0x04)
    $bytes = [IO.File]::ReadAllBytes((Resolve-Path $Path).Path)
    if ($bytes.Length -lt $expected.Length) { throw "$Path is too small to be a Lua dump." }
    for ($i = 0; $i -lt $expected.Length; $i++) {
        if ($bytes[$i] -ne $expected[$i]) {
            $got = ($bytes[0..16] | ForEach-Object { $_.ToString('x2') }) -join ' '
            throw "$Path has the wrong dump header.`n  expected: 1b 4c 75 61 53 00 19 93 0d 0a 1a 0a 04 04 04 04 04`n  got:      $got"
        }
    }
    [pscustomobject]@{ Blob = Split-Path -Leaf $Path; Bytes = $bytes.Length; Header = 'ok (32-bit, 4x int/float)' }
}

New-Blob -OutFile 'data\sticktime.luac' -Strip
$results = @(Test-Blob 'data\sticktime.luac')

if (-not $SkipDebugBlob) {
    New-Blob -OutFile 'data\sticktime-dbg.luac'
    $results += Test-Blob 'data\sticktime-dbg.luac'
}

$results | Format-Table -AutoSize
