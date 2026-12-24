# Packages a clean, redistributable SVO-888-win64.zip without personal configs or usage stats.
param(
    [string]$OutZip = ""
)

$ErrorActionPreference = "Stop"
$RepoRoot = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path
$DistWin  = Join-Path $RepoRoot "dist-win"
$UnixCfg  = Join-Path $RepoRoot "unix_env\kiwi.config"
$DistTpl  = Join-Path $PSScriptRoot "dist"

if (-not $OutZip) {
    $OutZip = Join-Path $RepoRoot "SVO-888-win64.zip"
}

$ExePath = Join-Path $DistWin "websdr.exe"
if (-not (Test-Path -LiteralPath $ExePath)) {
    throw "websdr.exe not found in $DistWin. Build and deploy first."
}

$Stage = Join-Path ([System.IO.Path]::GetTempPath()) ("svo888_pkg_" + [System.Guid]::NewGuid().ToString("N"))
$PkgDir = Join-Path $Stage "SVO-888"
$PkgCfg = Join-Path $PkgDir "config"
New-Item -ItemType Directory -Force -Path $PkgCfg | Out-Null

try {
    # 1. Binary + MSYS2 runtime DLLs
    Copy-Item -LiteralPath $ExePath -Destination (Join-Path $PkgDir "websdr.exe")
    Get-ChildItem -LiteralPath $DistWin -Filter "lib*.dll" | ForEach-Object {
        Copy-Item -LiteralPath $_.FullName -Destination (Join-Path $PkgDir $_.Name)
    }

    # 2. Clean launcher & default config template
    Copy-Item -LiteralPath (Join-Path $DistTpl "run_svo888.bat") -Destination (Join-Path $PkgDir "run_svo888.bat")
    Copy-Item -LiteralPath (Join-Path $DistTpl "run_svo888.ps1") -Destination (Join-Path $PkgDir "run_svo888.ps1")
    Copy-Item -LiteralPath (Join-Path $DistTpl "svo888.conf.example") -Destination (Join-Path $PkgDir "svo888.conf")
    Copy-Item -LiteralPath (Join-Path $RepoRoot "README.md") -Destination (Join-Path $PkgDir "README.md")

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
