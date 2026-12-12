# Copyright (C) 2026-2027 Dyne.org foundation
# Designed, written and maintained by Denis Roio <jaromil@dyne.org>
# SPDX-License-Identifier: GPL-3.0-or-later
param(
    [Parameter(Mandatory)][string]$Package,
    [Parameter(Mandatory)][string]$Version,
    [string[]]$XsixelArchitectures
)

$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $true
$client = Join-Path $Package 'bin/sixel-desktop.exe'
$font = Join-Path $Package 'share/sixel-desktop/fonts/DejaVuSansMono.ttf'
if (-not (Test-Path -LiteralPath $font -PathType Leaf)) { throw 'Packaged font is missing' }
if ((& $client --version) -cne "sixel-desktop $Version") { throw 'Wrong version in installed Windows client' }
if ($XsixelArchitectures.Count) {
    $embedded = @(& $client --xsixel-architectures)
    if (($embedded -join ',') -cne ($XsixelArchitectures -join ',')) {
        throw "Unexpected Windows Xsixel payloads: $embedded"
    }
}

$replay = Join-Path $env:RUNNER_TEMP 'windows replay.bin'
$replies = Join-Path $env:RUNNER_TEMP 'windows replies.bin'
$esc = [char]27
$stream = "Windows SIXEL$esc" + 'Pq#1;2;100;0;0!8~' + $esc + '\' + $esc + '[c'
[IO.File]::WriteAllBytes($replay, [Text.Encoding]::ASCII.GetBytes($stream))
$app = Start-Process -FilePath $client -ArgumentList ('--replay "{0}" --replies "{1}"' -f $replay, $replies) -NoNewWindow -PassThru
try {
    $timeout = [Diagnostics.Stopwatch]::StartNew()
    do {
        if ($app.HasExited) { throw "Windows replay exited early with status $($app.ExitCode)" }
        $reply = Get-Item -LiteralPath $replies -ErrorAction SilentlyContinue
        if ($reply.Length -gt 0 -and $app.CloseMainWindow()) { break }
        Start-Sleep -Milliseconds 100
    } while ($timeout.Elapsed.TotalSeconds -lt 25)
    if (-not $app.WaitForExit(5000) -or $app.ExitCode -ne 0) { throw 'SDL window did not close cleanly' }
    $actual = [Text.Encoding]::ASCII.GetString([IO.File]::ReadAllBytes($replies))
    if ($actual -cne ([string]$esc + '[?63;4c')) { throw 'Unexpected VT capability reply from the packaged client' }
    Write-Output 'Installed Windows client opened a native SDL window, replied to a SIXEL replay, and closed cleanly.'
} finally {
    if (-not $app.HasExited) { $app.Kill(); $app.WaitForExit() }
    $app.Dispose()
}

$listener = [Net.Sockets.TcpListener]::new([Net.IPAddress]::Loopback, 0)
$listener.Start()
$app = $null
try {
    $port = $listener.LocalEndpoint.Port
    $accepted = $listener.AcceptTcpClientAsync()
    # The loopback peer only exchanges SSH identification. No authentication is attempted.
    $sshArguments = @(
        'ci@127.0.0.1', '--port', $port, '--identity', 'unused', '--known-hosts', 'unused'
    )
    if ($XsixelArchitectures.Count) { $sshArguments += '--xsixel', '--window-manager', 'wmaker' }
    $app = Start-Process -FilePath $client -NoNewWindow -PassThru -ArgumentList $sshArguments
    if (-not $accepted.Wait(15000)) { throw 'Windows SSH client did not connect to loopback' }
    $peer = $accepted.Result
    try {
        $network = $peer.GetStream()
        $network.ReadTimeout = 5000
        $serverBanner = [Text.Encoding]::ASCII.GetBytes("SSH-2.0-sixel-ci" + [Environment]::NewLine)
        $network.Write($serverBanner, 0, $serverBanner.Length)
        $reader = [IO.StreamReader]::new($network)
        if ($reader.ReadLine() -cnotlike 'SSH-2.0-libssh2*') { throw 'Expected a libssh2 client identification' }
    } finally {
        $peer.Dispose()
    }
    if (-not $app.WaitForExit(5000) -or $app.ExitCode -ne 1) { throw 'SSH client did not report the interrupted handshake' }
    Write-Output 'Installed Windows client connected through Winsock and handled an interrupted SSH handshake.'
} finally {
    $listener.Stop()
    if ($null -ne $app) {
        if (-not $app.HasExited) { $app.Kill(); $app.WaitForExit() }
        $app.Dispose()
    }
}
