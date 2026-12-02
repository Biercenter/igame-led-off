<#
    build.ps1 - 编译 iGame 灯效开机自动关闭

    用法：
        .\build.ps1                     只编译两个 exe，产物在 dist\
        .\build.ps1 -Installer          额外打安装包（需要 Inno Setup）
        .\build.ps1 -Installer -DllDir "C:\path\to\iGameAPI"

    DLL 不在仓库里，打安装包时会从 -DllDir 或 %ProgramData%\GpuLedOff\iGameAPI 取。
#>

param(
    [switch]$Installer,
    [string]$DllDir = '',
    [string]$Iscc   = ''
)

$ErrorActionPreference = 'Stop'
$Root = Split-Path -Parent $MyInvocation.MyCommand.Path
$Dist = Join-Path $Root 'dist'
$Stage = Join-Path $Root 'stage'

function Info($m) { Write-Host "  $m" -ForegroundColor Gray }
function Ok($m)   { Write-Host "  [OK] $m" -ForegroundColor Green }
function Warn($m) { Write-Host "  [!]  $m" -ForegroundColor Yellow }
function Die($m)  { Write-Host "  [X]  $m" -ForegroundColor Red; exit 1 }

Write-Host "`n=== iGame 灯效开机自动关闭 · 编译 ===`n" -ForegroundColor Cyan

# ---------- 工具链 ----------
$gcc = (Get-Command gcc.exe -ErrorAction SilentlyContinue).Source
if (-not $gcc) {
    Warn ' PATH 里没有 gcc.exe'
    Info '需要 MinGW-w64。推荐 w64devkit：https://github.com/skeeto/w64devkit/releases'
    Info '解压后把 bin 目录加进 PATH，或直接用完整路径调用本脚本所在目录的 gcc'
    Die  '找不到编译器'
}
$ver = (& $gcc --version 2>&1 | Select-Object -First 1)
Ok "编译器：$ver"

if (-not (Test-Path $Dist)) { New-Item -ItemType Directory -Path $Dist -Force | Out-Null }

# ---------- 编译 ----------
Write-Host "`n[1/3] 资源（图标 + 清单）" -ForegroundColor Cyan
$windres = Join-Path (Split-Path $gcc -Parent) 'windres.exe'
if (-not (Test-Path $windres)) { $windres = (Get-Command windres.exe -ErrorAction SilentlyContinue).Source }
if (-not $windres) { Die '找不到 windres.exe（随 MinGW-w64 / w64devkit 一起提供）' }
$res = Join-Path $Dist 'settings_res.o'
Push-Location (Join-Path $Root 'src')
& $windres settings.rc -o $res
Pop-Location
if ($LASTEXITCODE -ne 0) { Die '资源编译失败' }
Ok ("settings_res.o  " + (Get-Item $res).Length + " 字节")

Write-Host "`n[2/3] 主程序" -ForegroundColor Cyan
$out1 = Join-Path $Dist 'GpuLedOff.exe'
& $gcc -O2 -s -mwindows -o $out1 (Join-Path $Root 'src\ledoff.c') `
    -lshell32 -ladvapi32 -luser32 -lole32 -lgdi32 -lm
if ($LASTEXITCODE -ne 0) { Die '主程序编译失败' }
Ok ("GpuLedOff.exe  " + (Get-Item $out1).Length + " 字节")

Write-Host "`n[3/3] 设置窗口" -ForegroundColor Cyan
$out2 = Join-Path $Dist 'LightSettings.exe'
& $gcc -O2 -s -municode -mwindows -o $out2 (Join-Path $Root 'src\settings.c') $res `
    -luser32 -lgdi32 -lshell32 -lcomctl32 -ladvapi32
if ($LASTEXITCODE -ne 0) { Die '设置窗口编译失败' }
Ok ("LightSettings.exe  " + (Get-Item $out2).Length + " 字节")

# ---------- 安装包 ----------
if ($Installer) {
    Write-Host "`n[附加] 打安装包" -ForegroundColor Cyan

    if (-not $Iscc) {
        foreach ($c in @(
            "$env:ProgramFiles\Inno Setup 7\ISCC.exe",
            "$env:ProgramFiles\Inno Setup 6\ISCC.exe",
            "${env:ProgramFiles(x86)}\Inno Setup 6\ISCC.exe"
        )) { if (Test-Path $c) { $Iscc = $c; break } }
    }
    if (-not $Iscc -or -not (Test-Path $Iscc)) {
        Warn ' 找不到 ISCC.exe（Inno Setup），跳过安装包'
        Info '下载：https://jrsoftware.org/isdl.php'
        Info '或用 -Iscc "C:\path\to\ISCC.exe" 指定'
        exit 0
    }
    Ok "ISCC: $Iscc"

    # 找 DLL
    $srcDll = $DllDir
    if (-not $srcDll) {
        $guess = Join-Path $env:ProgramData 'GpuLedOff\iGameAPI'
        if (Test-Path $guess) { $srcDll = $guess }
    }
    if (-not $srcDll -or -not (Test-Path $srcDll)) {
        Warn ' 找不到厂商 DLL 目录'
        Info '用 -DllDir 指定，例如：'
        Info '  .\build.ps1 -Installer -DllDir "C:\Program Files\iGame Center\iGameAPI"'
        Info '安装包需要这些 DLL 才能工作，已跳过'
        exit 0
    }

    $dlls = Get-ChildItem $srcDll -Filter *.dll -File
    if ($dlls.Count -lt 6) { Warn (" DLL 只有 " + $dlls.Count + " 个，可能不完整") }
    Ok ("DLL 来源：" + $srcDll + "（" + $dlls.Count + " 个）")

    if (Test-Path $Stage) { Remove-Item $Stage -Recurse -Force }
    New-Item -ItemType Directory -Path $Stage -Force | Out-Null
    Copy-Item $out1, $out2 $Stage -Force
    $dlls | ForEach-Object { Copy-Item $_.FullName $Stage -Force }

    $iss = Join-Path $Root 'installer\setup.iss'
    $log = & $Iscc $iss 2>&1
    if ($LASTEXITCODE -ne 0) {
        $log | Where-Object { $_ -match 'Error|error' } | ForEach-Object { Write-Host "  $_" -ForegroundColor Red }
        Die '安装包编译失败'
    }
    $setup = Join-Path $Dist 'iGameLedOff_Setup.exe'
    if (Test-Path $setup) { Ok ("iGameLedOff_Setup.exe  " + (Get-Item $setup).Length + " 字节") }
}

Write-Host "`n完成。产物在 $Dist`n" -ForegroundColor Cyan
Info '运行前记得把厂商 DLL 放到 exe 同级的 iGameAPI\ 子目录里，见 README。'
Write-Host ''
