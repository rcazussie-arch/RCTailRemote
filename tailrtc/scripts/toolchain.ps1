# Shared toolchain discovery for the Windows build scripts (dot-source this file).
# Puts cmake.exe on PATH (it may only be bundled with Visual Studio Build Tools) and
# picks the matching Visual Studio CMake generator so a plain NMake default is never used.
function Find-VsRoot {
    foreach ($base in @(${env:ProgramFiles(x86)}, $env:ProgramFiles)) {
        if (-not $base) { continue }
        $vsRoot = Join-Path $base 'Microsoft Visual Studio'
        if (-not (Test-Path -LiteralPath $vsRoot)) { continue }
        foreach ($ver in (Get-ChildItem -LiteralPath $vsRoot -Directory -ErrorAction SilentlyContinue | Where-Object { $_.Name -match '^\d+$' } | Sort-Object { [int]$_.Name } -Descending)) {
            foreach ($ed in (Get-ChildItem -LiteralPath $ver.FullName -Directory -ErrorAction SilentlyContinue)) {
                if (Test-Path -LiteralPath (Join-Path $ed.FullName 'VC\Tools\MSVC')) {
                    return [pscustomobject]@{ Version = [int]$ver.Name; Path = $ed.FullName }
                }
            }
        }
    }
    return $null
}
$script:VsInstall = Find-VsRoot
if (-not (Get-Command cmake.exe -ErrorAction SilentlyContinue) -and $script:VsInstall) {
    $cmakeBin = Join-Path $script:VsInstall.Path 'Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin'
    if (Test-Path -LiteralPath (Join-Path $cmakeBin 'cmake.exe')) { $env:PATH = "$cmakeBin;$env:PATH" }
}
if (-not (Get-Command cmake.exe -ErrorAction SilentlyContinue)) {
    throw 'cmake.exe not found (install CMake or Visual Studio C++ Build Tools).'
}
# Visual Studio generators cannot see unregistered Build Tools installs, so build with Ninja Multi-Config
# inside the x64 developer environment (vcvars64) instead. Same Release/MinSizeRel output layout as MSBuild.
function Import-VcEnv {
    if (Get-Command cl.exe -ErrorAction SilentlyContinue) { return }
    if (-not $script:VsInstall) { throw 'Visual Studio C++ Build Tools not found.' }
    $vcvars = Join-Path $script:VsInstall.Path 'VC\Auxiliary\Build\vcvars64.bat'
    if (-not (Test-Path -LiteralPath $vcvars)) { throw "vcvars64.bat not found: $vcvars" }
    $dump = & cmd.exe /c "`"$vcvars`" >nul && set"
    foreach ($line in $dump) {
        $i = $line.IndexOf('=')
        if ($i -gt 0) { Set-Item -Path ("Env:" + $line.Substring(0, $i)) -Value $line.Substring($i + 1) }
    }
    if (-not (Get-Command cl.exe -ErrorAction SilentlyContinue)) { throw 'cl.exe not available after vcvars64.' }
}
Import-VcEnv
if (-not (Get-Command ninja.exe -ErrorAction SilentlyContinue) -and $script:VsInstall) {
    $ninjaDir = Join-Path $script:VsInstall.Path 'Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja'
    if (Test-Path -LiteralPath (Join-Path $ninjaDir 'ninja.exe')) { $env:PATH = "$ninjaDir;$env:PATH" }
}
if (-not (Get-Command ninja.exe -ErrorAction SilentlyContinue)) { throw 'ninja.exe not found.' }
$script:CmakeGenerator = @(
    '-G', 'Ninja Multi-Config',
    '-Wno-dev',
    '-DCMAKE_POLICY_DEFAULT_CMP0141=NEW',
    '-DCMAKE_MSVC_DEBUG_INFORMATION_FORMAT=Embedded',
    '-DCMAKE_CONFIGURATION_TYPES=Release;MinSizeRel;Debug',
    '-DCMAKE_DEFAULT_BUILD_TYPE=Release'
)

# Native tools write progress/warnings to stderr; do not let that abort scripts running with 'Stop'.
function Invoke-Native {
    param([Parameter(Mandatory)][string]$Exe, [Parameter(ValueFromRemainingArguments)]$Args)
    $prev = $ErrorActionPreference; $ErrorActionPreference = 'Continue'
    try { & $Exe @Args 2>&1 | ForEach-Object { "$_" } | Out-Host } finally { $ErrorActionPreference = $prev }
    return $LASTEXITCODE
}
