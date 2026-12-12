# Copyright (C) 2026-2027 Dyne.org foundation
# Designed, written and maintained by Denis Roio <jaromil@dyne.org>
# SPDX-License-Identifier: GPL-3.0-or-later
[CmdletBinding(DefaultParameterSetName = 'Build')]
param(
    [Parameter(Mandatory)][ValidatePattern('^\d+\.\d+\.\d+$')][string]$Version,
    [Parameter(Mandatory)][string]$OutputDirectory,
    [Parameter(Mandatory, ParameterSetName = 'Build')][string]$Build,
    [Parameter(ParameterSetName = 'Build')][string]$Configuration = 'Release',
    [Parameter(ParameterSetName = 'Build')][string]$DependencyShare,
    [Parameter(Mandatory, ParameterSetName = 'Stage')][string]$Stage,
    [string]$Compiler = $env:ISCC,
    [string]$Python = 'python'
)

$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $true
if (-not $Compiler) {
    $Compiler = (Get-Command ISCC.exe -CommandType Application -ErrorAction SilentlyContinue).Source
    if (-not $Compiler) { $Compiler = Join-Path ${env:ProgramFiles(x86)} 'Inno Setup 6/ISCC.exe' }
}
if (-not (Test-Path -LiteralPath $Compiler -PathType Leaf)) { throw "ISCC.exe was not found at $Compiler" }

$project = (Resolve-Path (Join-Path $PSScriptRoot '../..')).Path
$output = (New-Item -ItemType Directory -Force -Path $OutputDirectory).FullName
$include = New-TemporaryFile
$ownedStage = $null
try {
    if ($PSCmdlet.ParameterSetName -eq 'Build') {
        $ownedStage = Join-Path $Build "installer-stage-$([guid]::NewGuid())"
        $Stage = $ownedStage
        cmake --install $Build --config $Configuration --prefix $Stage
        Copy-Item -LiteralPath (Join-Path $project LICENSE), (Join-Path $project COPYING), (Join-Path $project 'docs/decoder-provenance.md') -Destination $Stage
        $licenses = New-Item -ItemType Directory -Path (Join-Path $Stage licenses)
        if ($DependencyShare) {
            $notices = @(Get-ChildItem -Path "$DependencyShare/*/copyright" -File)
            if (-not $notices.Count) { throw "No vcpkg license notices at $DependencyShare" }
            foreach ($notice in $notices) {
                Copy-Item -LiteralPath $notice.FullName -Destination (Join-Path $licenses.FullName "$($notice.Directory.Name).txt")
            }
        }
        foreach ($source in 'sixel', 'palette') {
            $header = (Get-Content -Raw (Join-Path $project "src/sixel/$source.c")) -split '(?m)^#include ', 2
            Set-Content -LiteralPath (Join-Path $licenses.FullName "xterm-$source.txt") -Value $header[0]
        }
    }
    $Stage = (Resolve-Path -LiteralPath $Stage).Path
    foreach ($required in 'bin/sixel-desktop.exe', 'bin/sixel-desktop-gui.exe',
                          'share/sixel-desktop/fonts/DejaVuSansMono.ttf', 'LICENSE', 'COPYING') {
        if (-not (Test-Path -LiteralPath (Join-Path $Stage $required) -PathType Leaf)) {
            throw "Required installer input is missing: $required"
        }
    }

    & $Python -B (Join-Path $PSScriptRoot 'product_metadata.py') inno `
        --product (Join-Path $PSScriptRoot product.json) --version $Version --output $include.FullName
    & $Compiler "/O$output" "/DProductInclude=$($include.FullName)" "/DMyAppVersion=$Version" `
        "/DStageDir=$Stage" (Join-Path $PSScriptRoot installer.iss)
    $asset = Join-Path $output sixel-desktop-windows-x86_64-setup.exe
    if (-not (Test-Path -LiteralPath $asset -PathType Leaf)) { throw "ISCC did not produce $asset" }
} finally {
    Remove-Item -LiteralPath $include.FullName -ErrorAction SilentlyContinue
    if ($ownedStage -and (Test-Path -LiteralPath $ownedStage)) {
        Remove-Item -LiteralPath $ownedStage -Recurse -Force
    }
}
