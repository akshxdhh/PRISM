param(
    [string]$BuildPreset = "windows-ninja-release",
    [string]$BuildDir = "build/windows-ninja-release",
    [string]$OutputRoot = "dist",
    [string]$Version = "1.0.0"
)

$ErrorActionPreference = "Stop"
$ProgressPreference = "SilentlyContinue"
$RepoRoot = Resolve-Path (Join-Path $PSScriptRoot "..")
Push-Location $RepoRoot

try {
    $OutAbs = Join-Path $RepoRoot $OutputRoot
    $FolderName = "PRISM-$Version-win64"
    $StageDir = Join-Path $OutAbs $FolderName
    $ZipPath = Join-Path $OutAbs "PRISM-$Version-win64-portable.zip"

    Write-Host "[PRISM] Installing Release bundle into '$StageDir'..."
    if (Test-Path $StageDir) { Remove-Item -Recurse -Force $StageDir }
    if (Test-Path $ZipPath) { Remove-Item -Force $ZipPath }

    cmake --install $BuildDir --prefix $StageDir
    if ($LASTEXITCODE -ne 0) { throw "cmake --install failed with exit code $LASTEXITCODE" }

    # Mark folder as portable so config/logs store neatly alongside prism.exe
    New-Item -ItemType File -Path (Join-Path $StageDir "portable.flag") -Force | Out-Null

    # Prune any unused dev/FFmpeg extras if present
    Remove-Item -Force -ErrorAction SilentlyContinue (Join-Path $StageDir "avdevice-*.dll")
    Remove-Item -Force -ErrorAction SilentlyContinue (Join-Path $StageDir "avfilter-*.dll")

    Write-Host "[PRISM] Creating portable ZIP archive '$ZipPath'..."
    Push-Location $OutAbs
    try {
        cmake -E tar cf $ZipPath --format=zip $FolderName
        if ($LASTEXITCODE -ne 0) { throw "ZIP packaging failed with exit code $LASTEXITCODE" }
    }
    finally {
        Pop-Location
    }

    Write-Host "[PRISM] Packaged successfully:"
    Write-Host "  Folder : $StageDir"
    Write-Host "  Archive: $ZipPath"
}
finally {
    Pop-Location
}
