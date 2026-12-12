# Copyright (C) 2026-2027 Dyne.org foundation
# Designed, written and maintained by Denis Roio <jaromil@dyne.org>
# SPDX-License-Identifier: GPL-3.0-or-later
param(
    [Parameter(Mandatory)][string]$Installer,
    [Parameter(Mandatory)][string]$Version,
    [switch]$Fixture,
    [string]$Receipt,
    [string[]]$XsixelArchitectures
)

$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $true
$Installer = (Resolve-Path -LiteralPath $Installer).Path
$product = Get-Content -Raw (Join-Path $PSScriptRoot '../tools/windows/product.json') | ConvertFrom-Json
$work = (New-Item -ItemType Directory -Force -Path (Join-Path $env:RUNNER_TEMP 'installer-smoke')).FullName
$upgradePath = Join-Path $work ('Install ' + [char]0x03a9 + ' with spaces')
$defaultPath = Join-Path $env:LOCALAPPDATA "Programs/$($product.name)"
$shortcut = Join-Path ([Environment]::GetFolderPath('Programs')) "$($product.name)/$($product.name).lnk"
$desktop = Join-Path ([Environment]::GetFolderPath('Desktop')) "$($product.name).lnk"
$marker = Join-Path $upgradePath 'user-owned.txt'
$silent = '/VERYSILENT /SUPPRESSMSGBOXES /NORESTART'

# WScript.Shell can convert Unicode shortcut data through the ANSI code page.
Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
using System.Runtime.InteropServices.ComTypes;
using System.Text;

public static class UnicodeShortcut
{
    [ComImport, Guid("000214F9-0000-0000-C000-000000000046")]
    [InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    private interface IShellLinkW
    {
        [PreserveSig] int GetPath([Out, MarshalAs(UnmanagedType.LPWStr)] StringBuilder path,
                                 int capacity, IntPtr findData, uint flags);
        [PreserveSig] int GetIDList(out IntPtr list);
        [PreserveSig] int SetIDList(IntPtr list);
        [PreserveSig] int GetDescription([Out, MarshalAs(UnmanagedType.LPWStr)] StringBuilder text, int capacity);
        [PreserveSig] int SetDescription([MarshalAs(UnmanagedType.LPWStr)] string text);
        [PreserveSig] int GetWorkingDirectory([Out, MarshalAs(UnmanagedType.LPWStr)] StringBuilder path, int capacity);
    }

    public static string[] Read(string shortcut)
    {
        var type = Type.GetTypeFromCLSID(new Guid("00021401-0000-0000-C000-000000000046"));
        var shell = Activator.CreateInstance(type);
        try {
            ((IPersistFile)shell).Load(shortcut, 0);
            var link = (IShellLinkW)shell;
            var target = new StringBuilder(32768);
            var work = new StringBuilder(32768);
            Marshal.ThrowExceptionForHR(link.GetPath(target, target.Capacity, IntPtr.Zero, 0));
            Marshal.ThrowExceptionForHR(link.GetWorkingDirectory(work, work.Capacity));
            return new[] { target.ToString(), work.ToString() };
        } finally {
            Marshal.FinalReleaseComObject(shell);
        }
    }
}
'@

function Invoke-Setup([string]$Executable, [string]$Arguments) {
    $process = Start-Process -FilePath $Executable -ArgumentList $Arguments -PassThru
    try {
        if (-not $process.WaitForExit(60000)) { throw "Setup timed out: $Executable" }
        if ($process.ExitCode -ne 0) { throw "$Executable exited with status $($process.ExitCode)" }
    } finally {
        if (-not $process.HasExited) { $process.Kill($true); $process.WaitForExit() }
        $process.Dispose()
    }
}

function Full-Path([string]$Path) {
    if ($Path) { [IO.Path]::GetFullPath($Path).TrimEnd('\') }
}

function Assert-Registration([string]$ExpectedVersion, [string]$Path) {
    $key = 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Uninstall\*'
    $entry = @(Get-ItemProperty $key | Where-Object DisplayName -eq $product.name)
    if ($entry.Count -ne 1 -or $entry[0].Publisher -cne $product.publisher -or
        $entry[0].DisplayVersion -cne $ExpectedVersion -or
        $entry[0].InstallLocation.TrimEnd('\') -ine $Path.TrimEnd('\')) {
        $entry | Select-Object DisplayName, Publisher, DisplayVersion, InstallLocation | Format-List | Out-Host
        throw 'Unexpected per-user Installed Apps registration'
    }
    if (-not (Test-Path -LiteralPath $shortcut -PathType Leaf)) { throw 'Start Menu shortcut is missing' }
    $actualTarget, $actualDirectory = [UnicodeShortcut]::Read($shortcut)
    $target = Join-Path $Path "bin/$($product.guiExecutable)"
    if ((Full-Path $actualTarget) -ine (Full-Path $target) -or
        (Full-Path $actualDirectory) -ine (Full-Path $Path)) {
        throw "Start Menu shortcut target '$actualTarget' and working directory '$actualDirectory' did not match '$target' and '$Path'"
    }
    if (Test-Path -LiteralPath $desktop) { throw 'A default install created a desktop shortcut' }
}

function Remove-Installation([string]$Path, [string]$LogName) {
    $uninstaller = @(Get-ChildItem -LiteralPath $Path -Filter 'unins*.exe')
    if ($uninstaller.Count -ne 1) { throw 'Expected exactly one installed uninstaller' }
    $log = Join-Path $work $LogName
    Invoke-Setup $uninstaller[0].FullName "$silent /LOG=""$log"""
    if ((Test-Path -LiteralPath (Join-Path $Path "bin/$($product.executable)")) -or
        (Test-Path -LiteralPath $shortcut) -or
        @(Get-ItemProperty 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Uninstall\*' |
            Where-Object DisplayName -eq $product.name).Count) {
        throw 'Application files, shortcut, or registration survived uninstall'
    }
}

if ($Fixture) {
    $wizard = Start-Process -FilePath $Installer -ArgumentList '/SP- /NORESTART' -PassThru
    try {
        $clock = [Diagnostics.Stopwatch]::StartNew()
        do {
            if ($wizard.HasExited) { throw 'Interactive Setup exited before opening' }
            $window = Get-Process | Where-Object MainWindowTitle -eq "Setup - $($product.name)" | Select-Object -First 1
            if ($window) { break }
            Start-Sleep -Milliseconds 250
        } while ($clock.Elapsed.TotalSeconds -lt 20)
        if (-not $window) { throw 'Expected the interactive Inno Setup wizard to open' }
        Write-Output 'The classic interactive Setup wizard opened.'
    } finally {
        if (-not $wizard.HasExited) { $wizard.Kill($true); $wizard.WaitForExit() }
        $wizard.Dispose()
    }
    $fixtureLog = Join-Path $work 'fixture.log'
    Invoke-Setup $Installer "/SP- $silent /DIR=""$upgradePath"" /LOG=""$fixtureLog"""
    Assert-Registration $Version $upgradePath
    Set-Content -LiteralPath $marker -Value 'preserve me'
    Write-Output 'The older installer fixture registered per-user and installed into a path with spaces and Unicode.'
    exit 0
}

if (-not $Receipt) { throw 'A receipt path is required for the release installer' }
$metadata = (Get-Item -LiteralPath $Installer).VersionInfo
$fixedVersion = '{0}.{1}.{2}' -f $metadata.ProductMajorPart, $metadata.ProductMinorPart, $metadata.ProductBuildPart
# Inno fills the remainder of its reserved version-resource strings with spaces.
if ($fixedVersion -cne $Version -or $metadata.ProductPrivatePart -ne 0 -or
    "$($metadata.ProductVersion)".TrimEnd() -cne $Version -or
    "$($metadata.CompanyName)".TrimEnd() -cne $product.publisher -or
    "$($metadata.ProductName)".TrimEnd() -cne $product.name) {
    $metadata | Format-List CompanyName, ProductName, FileVersion, ProductVersion, ProductMajorPart,
        ProductMinorPart, ProductBuildPart, ProductPrivatePart | Out-Host
    throw "Unexpected Windows Setup version metadata for $Version"
}
$signature = (Get-AuthenticodeSignature -FilePath $Installer).Status.ToString()
if ($signature -ne 'NotSigned') { throw "Unexpected Setup signature state: $signature" }

$upgradeLog = Join-Path $work 'upgrade.log'
Invoke-Setup $Installer "/SP- $silent /LOG=""$upgradeLog"""
Assert-Registration $Version $upgradePath
if ((Get-Content -Raw -LiteralPath $marker).Trim() -cne 'preserve me') { throw 'Upgrade lost user data' }
$upgraded = Join-Path $upgradePath "bin/$($product.executable)"
if ((& $upgraded --version) -cne "$($product.name) $Version") { throw 'Upgrade did not replace the executable' }
Remove-Installation $upgradePath 'uninstall-upgrade.log'
if (-not (Test-Path -LiteralPath $marker -PathType Leaf)) { throw 'Uninstall removed the user-owned file' }

$installLog = Join-Path $work 'install.log'
Invoke-Setup $Installer "/SP- $silent /LOG=""$installLog"""
Assert-Registration $Version $defaultPath
Push-Location $work
try {
    & (Join-Path $PSScriptRoot 'check_windows_package.ps1') $defaultPath $Version $XsixelArchitectures
} finally {
    Pop-Location
}

$client = Full-Path (Join-Path $defaultPath "bin/$($product.executable)")
$installedProduct = (Get-Item -LiteralPath $client).VersionInfo
if ($installedProduct.ProductVersion -cne $Version -or $installedProduct.CompanyName -cne $product.publisher -or
    $installedProduct.ProductName -cne $product.name) { throw 'Unexpected installed client version metadata' }
foreach ($name in 'LICENSE', 'COPYING', 'licenses/sdl3.txt', 'licenses/sdl3-ttf.txt', 'licenses/libssh2.txt',
                    'licenses/openssl.txt', 'licenses/zlib.txt', 'licenses/xterm-sixel.txt') {
    if (-not (Test-Path -LiteralPath (Join-Path $defaultPath $name) -PathType Leaf)) { throw "Missing installed notice $name" }
}
Start-Process -FilePath $shortcut
$app = $null
try {
    $clock = [Diagnostics.Stopwatch]::StartNew()
    do {
        $app = Get-Process -Name sixel-desktop -ErrorAction SilentlyContinue |
            Where-Object { (Full-Path $_.Path) -ieq $client -and $_.MainWindowTitle -ceq 'sixel-desktop | Connect' } |
            Select-Object -First 1
        if ($app) { break }
        Start-Sleep -Milliseconds 200
    } while ($clock.Elapsed.TotalSeconds -lt 20)
    if (-not $app) { throw 'The Start Menu shortcut did not open the SSH connection form' }
    # Keep a process handle for the app launched by Explorer, so its status is available after exit.
    $null = $app.Handle
    if (-not $app.CloseMainWindow()) { throw 'Could not close the installed SSH connection form' }
    if (-not $app.WaitForExit(5000)) { throw 'Installed SSH connection form stayed open' }
    if ($app.ExitCode -ne 0) {
        throw "Installed SSH connection form exited with status '$($app.ExitCode)'"
    }
    Write-Output 'The installed Start Menu shortcut opened the SSH connection form.'
} finally {
    if ($app -and -not $app.HasExited) { $app.Kill(); $app.WaitForExit() }
    if ($app) { $app.Dispose() }
}
Remove-Installation $defaultPath 'uninstall.log'

[ordered]@{
    version = $Version
    commit = $env:GITHUB_SHA
    asset = [IO.Path]::GetFileName($Installer)
    architecture = 'x86_64'
    scope = 'current-user'
    authenticode = $signature
    sha256 = (Get-FileHash -LiteralPath $Installer -Algorithm SHA256).Hash.ToLowerInvariant()
} | ConvertTo-Json | Set-Content -LiteralPath $Receipt -Encoding utf8
Write-Output 'The release installer passed clean install, upgrade, shortcuts, installed application checks and uninstall.'
