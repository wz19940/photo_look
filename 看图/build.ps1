﻿﻿﻿﻿﻿﻿﻿﻿﻿﻿﻿﻿﻿﻿﻿﻿﻿﻿﻿﻿﻿﻿﻿﻿﻿﻿﻿﻿﻿﻿﻿﻿﻿﻿﻿﻿﻿﻿﻿$ErrorActionPreference = "Stop"
$root = $PSScriptRoot
$vs = "C:\Program Files\Microsoft Visual Studio\18\Community\SDK\ScopeCppSDK\vc15"
$cl = Join-Path $vs "VC\bin\cl.exe"
if (-not (Test-Path $cl)) {
    Write-Host "MSVC compiler not found: $cl" -ForegroundColor Red
    exit 1
}
$build = Join-Path $root "build"
if (-not (Test-Path $build)) { New-Item -ItemType Directory -Path $build | Out-Null }
$sources = Get-ChildItem (Join-Path $root "src") -Filter *.c | ForEach-Object { $_.FullName }
$incUm = Join-Path $vs "SDK\include\um"
$incShared = Join-Path $vs "SDK\include\shared"
$incUcrt = Join-Path $vs "SDK\include\ucrt"
$incVc = Join-Path $vs "VC\include"
$libSdk = Join-Path $vs "SDK\lib"
$libVc = Join-Path $vs "VC\lib"
$outExe = Join-Path $root "图管理.exe"
$linkExe = Join-Path $build "app.exe"
$outPdb = Join-Path $build "PhotoBridge.pdb"
$rc = Join-Path $vs "SDK\bin\rc.exe"
$res = Join-Path $build "app.res"
if (-not (Test-Path $rc)) {
    Write-Host "Resource compiler not found: $rc" -ForegroundColor Red
    exit 1
}
Push-Location $root
& $rc /nologo /fo $res "app.rc"
Pop-Location
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

$args = @(
    "/nologo", "/utf-8", "/W3", "/O2", "/MT",
    "/D_CRT_SECURE_NO_WARNINGS", "/DUNICODE", "/D_UNICODE",
    "/Fo$build\\", "/Fd$outPdb",
    "/I$incUm", "/I$incShared", "/I$incUcrt", "/I$incVc"
)
$args += $sources
$args += $res
$args += @(
    "/Fe$linkExe",
    "/link", "/SUBSYSTEM:WINDOWS", "/MANIFEST:NO",
    "/LIBPATH:$libSdk", "/LIBPATH:$libVc",
    "user32.lib", "gdi32.lib", "ole32.lib", "oleaut32.lib", "shell32.lib",
    "shlwapi.lib", "comctl32.lib", "comdlg32.lib", "uuid.lib",
    "windowscodecs.lib", "msimg32.lib", "advapi32.lib", "propsys.lib", "uxtheme.lib",
    "mfplay.lib", "mfplat.lib", "mfuuid.lib"
)

Write-Host "Building PhotoBridge..." -ForegroundColor Cyan
& $cl @args
if ($LASTEXITCODE -ne 0) {
    Write-Host "Build failed (exit $LASTEXITCODE)." -ForegroundColor Red
    exit $LASTEXITCODE
}
Copy-Item -Force $linkExe $outExe
Write-Host "Built: $outExe" -ForegroundColor Green
