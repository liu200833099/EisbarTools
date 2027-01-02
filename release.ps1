<#
.SYNOPSIS
    EisbarTools 一键发版与 GitHub Releases 打包发布脚本

.DESCRIPTION
    自动同步版本号 (VERSION / ui/package.json / ui/package-lock.json)、检查/生成离线更新日志、
    构建 EisbarTools.exe、打包标准便携发布包与 SHA-256 校验文件 (SHA256SUMS.txt)，
    并支持一键创建 Git Tag 与推送 GitHub Release（让客户端自动更新直接检测到新版本）。

.EXAMPLE
    # 仅本地编译并生成 v1.0.1 发布资产到 releases/v1.0.1/
    pwsh -NoProfile -File .\release.ps1 -Version 1.0.1 -Notes "新增多屏电量卡片缩放与老板键优化"

.EXAMPLE
    # 编译打包并直接发布到 GitHub Releases（需先登录 gh 或设置 $env:GITHUB_TOKEN）
    pwsh -NoProfile -File .\release.ps1 -Version 1.0.1 -Notes "常规优化" -PublishGitHub

.EXAMPLE
    # 复用当前 deploy_dist 仅重新打包当前 VERSION
    pwsh -NoProfile -File .\release.ps1 -SkipBuild
#>

[CmdletBinding()]
param(
    [string]$Version = '',
    [string]$Notes = '',
    [switch]$SkipBuild,
    [switch]$SkipUI,
    [switch]$PublishGitHub,
    [string]$Repo = 'liu200833099/EisbarTools'
)

$ErrorActionPreference = 'Stop'
$RootDir = Split-Path -Parent $MyInvocation.MyCommand.Path
Set-Location $RootDir

function Write-Step([string]$msg) {
    Write-Host "`n==> $msg" -ForegroundColor Cyan
}

# 1. 解析并校验目标版本号
$versionFile = Join-Path $RootDir 'VERSION'
if ([string]::IsNullOrWhiteSpace($Version)) {
    if (-not (Test-Path -LiteralPath $versionFile)) {
        throw "VERSION file not found: $versionFile"
    }
    $Version = (Get-Content -LiteralPath $versionFile -Raw).Trim()
}
$Version = $Version.Trim().TrimStart('v', 'V')
if ($Version -notmatch '^\d+\.\d+\.\d+$') {
    throw "Invalid SemVer version '$Version'. Expected format: X.Y.Z (e.g. 1.0.1)"
}
$Tag = "v$Version"
Write-Step "准备发布 EisbarTools $Tag"

# 2. 同步 VERSION、ui/package.json、ui/package-lock.json
$utf8NoBom = New-Object System.Text.UTF8Encoding($false)
[System.IO.File]::WriteAllText($versionFile, "$Version`n", $utf8NoBom)

$pkgJsonPath = Join-Path $RootDir 'ui\package.json'
if (Test-Path -LiteralPath $pkgJsonPath) {
    $pkgRaw = [System.IO.File]::ReadAllText($pkgJsonPath)
    $pkgUpdated = [regex]::Replace($pkgRaw, '("version"\s*:\s*)"[^"]+"', "`$1`"$Version`"", 1)
    if ($pkgUpdated -ne $pkgRaw) {
        [System.IO.File]::WriteAllText($pkgJsonPath, $pkgUpdated, $utf8NoBom)
    }
}

$pkgLockPath = Join-Path $RootDir 'ui\package-lock.json'
if (Test-Path -LiteralPath $pkgLockPath) {
    $lockRaw = [System.IO.File]::ReadAllText($pkgLockPath)
    # 同时替换顶层 version 与 packages[""].version
    $lockUpdated = [regex]::Replace(
        $lockRaw,
        '("name"\s*:\s*"tools3000-ui"\s*,\s*"version"\s*:\s*)"[^"]+"',
        "`$1`"$Version`""
    )
    if ($lockUpdated -ne $lockRaw) {
        [System.IO.File]::WriteAllText($pkgLockPath, $lockUpdated, $utf8NoBom)
    }
}
& (Join-Path $RootDir 'scripts/sync-native-versions.ps1') -Version $Version
Write-Host "[OK] 已同步主程序、前端和原生组件版本号至 $Version"

# 3. 确保 docs/RELEASE_NOTES_vX.Y.Z.md 存在（供前端离线更新日志与 GitHub Release 正文使用）
$docsDir = Join-Path $RootDir 'docs'
if (-not (Test-Path -LiteralPath $docsDir)) {
    New-Item -ItemType Directory -Path $docsDir -Force | Out-Null
}
$notesPath = Join-Path $docsDir "RELEASE_NOTES_$Tag.md"
if (-not (Test-Path -LiteralPath $notesPath)) {
    $summaryZh = if ([string]::IsNullOrWhiteSpace($Notes)) { "常规功能优化与稳定性改进。" } else { $Notes.Trim() }
    $summaryEn = if ([string]::IsNullOrWhiteSpace($Notes)) { "General improvements and stability fixes." } else { $Notes.Trim() }
    $template = @"
# EisbarTools $Tag

## 核心更新内容

$summaryZh

### 更新要点

- **功能优化与修复**：$summaryZh

## English Release Highlights

$summaryEn

### Highlights

- **Improvements & Fixes**: $summaryEn
"@
    [System.IO.File]::WriteAllText($notesPath, $template, $utf8NoBom)
    Write-Host "[OK] 已生成更新日志模板: docs/RELEASE_NOTES_$Tag.md"
} else {
    Write-Host "[OK] 复用已有更新日志: docs/RELEASE_NOTES_$Tag.md"
}

# 4. 构建前端与 C++/Rust 产物
if (-not $SkipBuild) {
    if (-not $SkipUI) {
        Write-Step "构建前端 UI 并执行静态门禁"
        Push-Location (Join-Path $RootDir 'ui')
        try {
            $env:NODE_OPTIONS = '--max-old-space-size=6144'
            npm run build
            if ($LASTEXITCODE -ne 0) { throw "UI build failed with exit code $LASTEXITCODE" }
        } finally {
            Pop-Location
        }
    }

    Write-Step "编译并部署原生二进制至 deploy_dist/"
    & (Join-Path $RootDir 'deploy.ps1') -SkipUI -SkipTests -SkipInstaller
    if ($LASTEXITCODE -ne 0) { throw "deploy.ps1 failed with exit code $LASTEXITCODE" }
}

$distDir = Join-Path $RootDir 'deploy_dist'
$mainExe = Join-Path $distDir 'EisbarTools.exe'
if (-not (Test-Path -LiteralPath $mainExe -PathType Leaf)) {
    throw "未找到打包主程序: $mainExe，请先移除 -SkipBuild 完成编译。"
}

& (Join-Path $RootDir 'scripts/verify-version.ps1') -Tag $Tag -BinaryDir $distDir -RequireBinary

# 5. 组装纯净便携发布包（与 UpdateChecker::buildStandardReleaseAssetName 命名 100% 对齐）
Write-Step "打包标准便携发布资产"
$releaseDir = Join-Path $RootDir "releases\$Tag"
New-Item -ItemType Directory -Path $releaseDir -Force | Out-Null

$assetName = "EisbarTools-$Tag-win-x64-portable.zip"
$zipPath = Join-Path $releaseDir $assetName
$shaSinglePath = Join-Path $releaseDir "$assetName.sha256"
$shaSumsPath = Join-Path $releaseDir 'SHA256SUMS.txt'

$stageDir = Join-Path ([System.IO.Path]::GetTempPath()) ("EisbarTools_ReleaseStage_" + $PID + "_" + [DateTime]::UtcNow.Ticks)
New-Item -ItemType Directory -Path $stageDir -Force | Out-Null

try {
    $excludeDirs = @('data', 'config', 'logs', 'snapshots', 'perf', 'quickhide', 'updates', 'screenshots', 'recordings', 'clipboard', '.tools3000', '.eisbartools')
    $excludeExts = @('.pdb', '.ilk', '.exp', '.lib', '.log')

    $distFull = [System.IO.Path]::GetFullPath($distDir).TrimEnd('\') + '\'
    $files = Get-ChildItem -LiteralPath $distDir -Recurse -File
    foreach ($f in $files) {
        $rel = $f.FullName.Substring($distFull.Length)
        $topSeg = ($rel -split '[\\/]')[0]
        if ($excludeDirs -contains $topSeg.ToLowerInvariant()) { continue }
        if ($excludeExts -contains $f.Extension.ToLowerInvariant()) { continue }

        $dst = Join-Path $stageDir $rel
        $dstParent = Split-Path -Parent $dst
        if ($dstParent -and -not (Test-Path -LiteralPath $dstParent)) {
            New-Item -ItemType Directory -Path $dstParent -Force | Out-Null
        }
        Copy-Item -LiteralPath $f.FullName -Destination $dst -Force
    }

    # 写入便携版标记文件，确保客户端原地热更新自动识别为便携版
    [System.IO.File]::WriteAllText((Join-Path $stageDir 'portable.flag'), "EisbarTools Portable Edition $Tag`n", $utf8NoBom)

    if (Test-Path -LiteralPath $zipPath) {
        Remove-Item -LiteralPath $zipPath -Force
    }
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    [System.IO.Compression.ZipFile]::CreateFromDirectory($stageDir, $zipPath, [System.IO.Compression.CompressionLevel]::Optimal, $false)
} finally {
    if (Test-Path -LiteralPath $stageDir) {
        Remove-Item -LiteralPath $stageDir -Recurse -Force -ErrorAction SilentlyContinue
    }
}

$hash = (Get-FileHash -LiteralPath $zipPath -Algorithm SHA256).Hash.ToLowerInvariant()
$sizeMB = [math]::Round((Get-Item -LiteralPath $zipPath).Length / 1MB, 2)
$sumLines = New-Object System.Collections.Generic.List[string]
$sumLines.Add("$hash  $assetName")
[System.IO.File]::WriteAllText($shaSinglePath, "$hash  $assetName`n", $utf8NoBom)

Write-Host "[OK] 便携包已生成: $zipPath ($sizeMB MB)" -ForegroundColor Green
Write-Host "[OK] 便携包 SHA-256: $hash"

# 5.5 若检测到 Inno Setup 6，自动同步生成 Windows 安装包 (EisbarTools-vX.Y.Z-Setup.exe)
$setupName = "EisbarTools-$Tag-Setup.exe"
$setupPath = Join-Path $releaseDir $setupName
$setupShaPath = Join-Path $releaseDir "$setupName.sha256"
$setupBuilt = $false

$isccCandidates = @(
    'C:\Program Files (x86)\Inno Setup 6\ISCC.exe',
    'C:\Program Files\Inno Setup 6\ISCC.exe',
    "$env:LOCALAPPDATA\Programs\Inno Setup 6\ISCC.exe"
)
$iscc = (Get-Command ISCC.exe -ErrorAction SilentlyContinue)?.Source
if (-not $iscc) {
    $iscc = $isccCandidates | Where-Object { Test-Path -LiteralPath $_ } | Select-Object -First 1
}
$issFile = Join-Path $RootDir 'packaging\installer\installer.iss'
if ($iscc -and (Test-Path -LiteralPath $issFile)) {
    Write-Step "编译 Windows 安装包 ($setupName)"
    $lzmaThreads = [Math]::Min([Math]::Max(2, [Environment]::ProcessorCount), 4)
    $innoArgs = @(
        "/O$releaseDir",
        "/DEisbarVersion=$Version",
        "/DTools3000Version=$Version",
        "/DTools3000Architecture=x64",
        "/DTools3000SetupBaseFilename=EisbarTools-$Tag-Setup",
        "/DDeployDir=$distDir",
        "/DLZMABlockThreads=$lzmaThreads"
    )
    & $iscc @innoArgs $issFile
    if ($LASTEXITCODE -ne 0) { throw "ISCC installer build failed with exit code $LASTEXITCODE" }
    if (Test-Path -LiteralPath $setupPath) {
        $setupBuilt = $true
        $setupHash = (Get-FileHash -LiteralPath $setupPath -Algorithm SHA256).Hash.ToLowerInvariant()
        $setupMB = [math]::Round((Get-Item -LiteralPath $setupPath).Length / 1MB, 2)
        [System.IO.File]::WriteAllText($setupShaPath, "$setupHash  $setupName`n", $utf8NoBom)
        $sumLines.Add("$setupHash  $setupName")
        Write-Host "[OK] 安装包已生成: $setupPath ($setupMB MB)" -ForegroundColor Green
        Write-Host "[OK] 安装包 SHA-256: $setupHash"
    }
}

[System.IO.File]::WriteAllText($shaSumsPath, (($sumLines -join "`n") + "`n"), $utf8NoBom)
Write-Host "[OK] 汇总校验文件: $shaSumsPath"

# 6. 可选：自动打 Tag 并发布到 GitHub Releases
if ($PublishGitHub) {
    Write-Step "发布 $Tag 至 GitHub Releases ($Repo)"
    $existingTag = git tag -l $Tag
    if ([string]::IsNullOrWhiteSpace($existingTag)) {
        git tag -a $Tag -m "Release $Tag"
    }
    git push origin $Tag

    $uploadAssets = New-Object System.Collections.Generic.List[string]
    $uploadAssets.Add($zipPath)
    $uploadAssets.Add($shaSinglePath)
    if ($setupBuilt) {
        $uploadAssets.Add($setupPath)
        $uploadAssets.Add($setupShaPath)
    }
    $uploadAssets.Add($shaSumsPath)

    $ghCmd = Get-Command gh -ErrorAction SilentlyContinue
    if ($ghCmd) {
        gh release create $Tag @uploadAssets `
            --repo $Repo `
            --title "EisbarTools $Tag" `
            --notes-file $notesPath
        if ($LASTEXITCODE -ne 0) { throw "gh release create failed with exit code $LASTEXITCODE" }
        Write-Host "[OK] 已通过 gh CLI 成功发布 GitHub Release: https://github.com/$Repo/releases/tag/$Tag" -ForegroundColor Green
    } elseif (-not [string]::IsNullOrWhiteSpace($env:GITHUB_TOKEN)) {
        $headers = @{
            Authorization = "Bearer $($env:GITHUB_TOKEN)"
            Accept = 'application/vnd.github+json'
            'X-GitHub-Api-Version' = '2022-11-28'
            'User-Agent' = 'EisbarTools-ReleaseScript'
        }
        $bodyObj = @{
            tag_name = $Tag
            name = "EisbarTools $Tag"
            body = [System.IO.File]::ReadAllText($notesPath)
            draft = $false
            prerelease = $false
        } | ConvertTo-Json -Depth 4
        $rel = Invoke-RestMethod -Method Post -Uri "https://api.github.com/repos/$Repo/releases" -Headers $headers -Body $bodyObj -ContentType 'application/json; charset=utf-8'
        $uploadBase = ($rel.upload_url -replace '\{\?name,label\}$', '')
        foreach ($assetFile in $uploadAssets) {
            $fileName = Split-Path -Leaf $assetFile
            $uploadUri = "$uploadBase?name=$([uri]::EscapeDataString($fileName))"
            $contentType = if ($fileName.EndsWith('.zip')) { 'application/zip' } elseif ($fileName.EndsWith('.exe')) { 'application/octet-stream' } else { 'text/plain; charset=utf-8' }
            Invoke-RestMethod -Method Post -Uri $uploadUri -Headers $headers -InFile $assetFile -ContentType $contentType | Out-Null
        }
        Write-Host "[OK] 已通过 GitHub REST API 成功发布 Release: $($rel.html_url)" -ForegroundColor Green
    } else {
        throw "未检测到 gh CLI 且未设置环境变量 GITHUB_TOKEN。请先运行 'gh auth login' 或设置 `$env:GITHUB_TOKEN 后重试。"
    }
}

Write-Host "`n[DONE] EisbarTools $Tag 发版流程完成！" -ForegroundColor Green
