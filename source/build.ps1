param(
    [string]$Zig = "zig"
)

$ErrorActionPreference = "Stop"

$scriptDir = Split-Path -Parent $MyInvocation.MyCommand.Path
$rootDir = Split-Path -Parent $scriptDir
$outDir = Join-Path (Join-Path $rootDir "Realistic Ammo Count") "native"
$srcFile = Join-Path $scriptDir "realistic_ammo_count.c"
$outDll = Join-Path $outDir "realistic_ammo_count.dll"

New-Item -ItemType Directory -Force -Path $outDir | Out-Null

$args = @(
    "cc",
    "-target", "x86_64-windows-gnu",
    "-shared",
    "-Os",
    "-s",
    "-ffunction-sections",
    "-fdata-sections",
    "-Wl,--gc-sections",
    "-DNDEBUG",
    "-Wall", "-Wextra", "-Werror",
    "-I", $scriptDir,
    "-o", $outDll,
    $srcFile,
    "-luser32",
    "-lkernel32"
)

& $Zig @args
if ($LASTEXITCODE -ne 0) {
    throw "Compilation failed with exit code $LASTEXITCODE"
}

Remove-Item -Force -ErrorAction SilentlyContinue (Join-Path $outDir "realistic_ammo_count.lib"), (Join-Path $outDir "realistic_ammo_count.pdb")

$info = Get-Item $outDll
Write-Output ("Built: {0} ({1} bytes)" -f $info.FullName, $info.Length)
