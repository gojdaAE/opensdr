# Packages a clean, redistributable OpenSDR-win64.zip without personal configs or usage stats.
param(
    [string]$OutZip = ""
)

$ErrorActionPreference = "Stop"
$RepoRoot = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path
$BuildWin = Join-Path $RepoRoot "build-win"
$DistWin  = Join-Path $RepoRoot "dist-win"
$UnixCfg  = Join-Path $RepoRoot "unix_env\kiwi.config"
$DistTpl  = Join-Path $PSScriptRoot "dist"

if (-not $OutZip) {
    $OutZip = Join-Path $RepoRoot "OpenSDR-win64.zip"
}

$ExePath = Join-Path $BuildWin "websdr.exe"
if (-not (Test-Path -LiteralPath $ExePath)) {
    $ExePath = Join-Path $DistWin "websdr.exe"
}
if (-not (Test-Path -LiteralPath $ExePath)) {
    throw "websdr.exe not found in $BuildWin or $DistWin. Build first."
}
$exeHash = (Get-FileHash -LiteralPath $ExePath -Algorithm SHA256).Hash.Substring(0, 12)
$exeTime = (Get-Item -LiteralPath $ExePath).LastWriteTime.ToString("yyyy-MM-dd HH:mm:ss")
Write-Host "Using binary: $ExePath (modified $exeTime, sha256=$exeHash...)" -ForegroundColor Cyan

$Stage = Join-Path ([System.IO.Path]::GetTempPath()) ("opensdr_pkg_" + [System.Guid]::NewGuid().ToString("N"))
$PkgDir = Join-Path $Stage "OpenSDR"
$PkgCfg = Join-Path $PkgDir "config"
New-Item -ItemType Directory -Force -Path $PkgCfg | Out-Null

try {
    # 1. Binary + runtime DLLs (MSYS2 UCRT64 + rtlsdr.dll / libusb-1.0.dll if present)
    $stagedExe = Join-Path $PkgDir "websdr.exe"
    Copy-Item -LiteralPath $ExePath -Destination $stagedExe
    $stripBin = "C:\msys64\ucrt64\bin\strip.exe"
    if (Test-Path -LiteralPath $stripBin) {
        & $stripBin --strip-unneeded $stagedExe
    }
    Get-ChildItem -LiteralPath $DistWin -Filter "*.dll" | ForEach-Object {
        Copy-Item -LiteralPath $_.FullName -Destination (Join-Path $PkgDir $_.Name)
    }

    # 2. Clean launcher, default config template, and RX-888 FX3 firmware
    Copy-Item -LiteralPath (Join-Path $DistTpl "run_opensdr.bat") -Destination (Join-Path $PkgDir "run_opensdr.bat")
    Copy-Item -LiteralPath (Join-Path $DistTpl "run_opensdr.ps1") -Destination (Join-Path $PkgDir "run_opensdr.ps1")
    Copy-Item -LiteralPath (Join-Path $DistTpl "opensdr.conf.example") -Destination (Join-Path $PkgDir "opensdr.conf")
    Copy-Item -LiteralPath (Join-Path $RepoRoot "README.md") -Destination (Join-Path $PkgDir "README.md")
    $fx3Fw = Join-Path $DistTpl "SDDC_FX3.img"
    if (Test-Path -LiteralPath $fx3Fw) {
        Copy-Item -LiteralPath $fx3Fw -Destination (Join-Path $PkgDir "SDDC_FX3.img")
    }

    # 3. Factory-clean config/ (dist.* renamed to active defaults + samples/, ZERO personal passwords/usage)
    $distMap = @{
        "dist.admin.json"               = "admin.json"
        "dist.config.js"                = "config.js"
        "dist.dx.json"                  = "dx.json"
        "dist.dx_community.json"        = "dx_community.json"
        "dist.dx_community_config.json" = "dx_community_config.json"
        "dist.dx_config.json"           = "dx_config.json"
        "dist.websdr.json"              = "websdr.json"
        "frpc.template.ini"             = "frpc.template.ini"
        "v.sed"                         = "v.sed"
    }
    foreach ($kv in $distMap.GetEnumerator()) {
        $srcFile = Join-Path $UnixCfg $kv.Key
        if (Test-Path -LiteralPath $srcFile) {
            Copy-Item -LiteralPath $srcFile -Destination (Join-Path $PkgCfg $kv.Value)
        }
    }
    $samplesSrc = Join-Path $UnixCfg "samples"
    if (Test-Path -LiteralPath $samplesSrc) {
        Copy-Item -Recurse -LiteralPath $samplesSrc -Destination (Join-Path $PkgCfg "samples")
    }

    if (Test-Path -LiteralPath $OutZip) {
        Remove-Item -Force -LiteralPath $OutZip
    }

    Add-Type -AssemblyName System.IO.Compression.FileSystem
    [System.IO.Compression.ZipFile]::CreateFromDirectory($PkgDir, $OutZip, [System.IO.Compression.CompressionLevel]::Optimal, $false)
    $sizeMb = [math]::Round((Get-Item -LiteralPath $OutZip).Length / 1MB, 2)
    Write-Host "Packaged clean release: $OutZip ($sizeMb MB)" -ForegroundColor Green
}
finally {
    Remove-Item -Recurse -Force -LiteralPath $Stage -ErrorAction SilentlyContinue
}
