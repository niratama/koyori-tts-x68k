# Build koyorid.x (Human68k Resident FM TTS Character Device Driver)
$ErrorActionPreference = "Stop"
$Root = Split-Path -Parent $MyInvocation.MyCommand.Path
$TC = Join-Path $Root "toolchains\m68k-xelf"
if (-not (Test-Path $TC) -and $env:M68K_XELF_DIR) {
    $TC = $env:M68K_XELF_DIR
}
if (-not (Test-Path $TC)) {
    throw "m68k-xelf toolchain not found at $TC (place elf2x68k in toolchains\m68k-xelf or set M68K_XELF_DIR)"
}
$GCC = Join-Path $TC "bin\m68k-xelf-gcc.exe"
$LD  = Join-Path $TC "bin\m68k-xelf-ld.bfd.exe"
$E2X = Join-Path $TC "bin\elf2x68k.py"
$GccLib = Join-Path $TC "lib\gcc\m68k-elf\13.5.0"
$ElfLib = Join-Path $TC "m68k-elf\lib"

Write-Host "[1/3] Compiling src/koyorid_x68k.c for MC68000..."
& $GCC -c -Os -m68000 -Wall -Wextra -Wno-unused-function -I (Join-Path $Root "src") -o (Join-Path $Root "koyorid_x68k.o") (Join-Path $Root "src\koyorid_x68k.c")

Write-Host "[2/3] Linking ELF..."
& $LD -Ttext=0 -q -z max-page-size=2 -dT x68k.ld --wrap __sflags `
    -o (Join-Path $Root "koyorid.elf") `
    (Join-Path $ElfLib "x68kcrt0.o") `
    (Join-Path $GccLib "crtbegin.o") `
    "-L$GccLib" "-L$ElfLib" `
    (Join-Path $Root "koyorid_x68k.o") `
    --start-group -lgcc -lc -lx68k -lx68kdos -lx68kiocs --end-group `
    (Join-Path $GccLib "crtend.o")

Write-Host "[3/3] Converting ELF -> Human68k .X executable..."
python $E2X -s -o (Join-Path $Root "koyorid.x") (Join-Path $Root "koyorid.elf")

Remove-Item -ErrorAction SilentlyContinue (Join-Path $Root "koyorid_x68k.o"), (Join-Path $Root "koyorid.elf")
$info = Get-Item (Join-Path $Root "koyorid.x")
Write-Host ("Built {0} ({1} bytes = {2:N2} KB)" -f $info.Name, $info.Length, ($info.Length / 1024.0))
