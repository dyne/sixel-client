; Copyright (C) 2026-2027 Dyne.org foundation
; Designed, written and maintained by Denis Roio <jaromil@dyne.org>
; SPDX-License-Identifier: GPL-3.0-or-later
#include ProductInclude

[Setup]
; The same AppId and scope are used for all upgrades.
AppId={{e990dbe5-91ec-4ef5-aa0d-7a7afd0457f3}
AppName={#ProductName}
AppVersion={#MyAppVersion}
AppPublisher={#ProductPublisher}
AppPublisherURL={#ProductHomepage}
VersionInfoCompany={#ProductPublisher}
VersionInfoProductName={#ProductName}
VersionInfoDescription={#ProductName} Setup
VersionInfoVersion={#ProductFixedVersion}
VersionInfoProductVersion={#ProductFixedVersion}
VersionInfoTextVersion={#MyAppVersion}
VersionInfoProductTextVersion={#MyAppVersion}
VersionInfoCopyright={#ProductCopyright}
DefaultDirName={localappdata}\Programs\{#ProductName}
DefaultGroupName={#ProductName}
DisableProgramGroupPage=yes
DisableWelcomePage=no
LicenseFile={#ProductLicenseFile}
UninstallDisplayName={#ProductName}
UninstallDisplayIcon={app}{#ProductBinSuffix}\{#ProductGuiExe}
PrivilegesRequired=lowest
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
WizardStyle=modern
SolidCompression=yes
OutputBaseFilename=sixel-desktop-windows-x86_64-setup

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"; Flags: unchecked

[Files]
Source: "{#StageDir}\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs

[Icons]
Name: "{group}\{#ProductName}"; Filename: "{app}{#ProductBinSuffix}\{#ProductGuiExe}"; WorkingDir: "{app}"
Name: "{userdesktop}\{#ProductName}"; Filename: "{app}{#ProductBinSuffix}\{#ProductGuiExe}"; WorkingDir: "{app}"; Tasks: desktopicon

[Run]
Filename: "{app}{#ProductBinSuffix}\{#ProductGuiExe}"; Description: "{cm:LaunchProgram,{#ProductName}}"; WorkingDir: "{app}"; Flags: nowait postinstall skipifsilent
