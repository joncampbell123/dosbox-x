<#
.SYNOPSIS
    Builds and boot-tests the DOSBox-X Kiosk Buildroot appliance in WSL from Windows.
.DESCRIPTION
    Windows front end of the buildroot-runner skill. Produces the working-tree diff with
    Windows git, converts paths, and runs scripts/wsl-buildroot.sh inside WSL.
.EXAMPLE
    pwsh -File .agents/skills/buildroot-runner/scripts/buildroot.ps1 -Action Sync
    pwsh -File .agents/skills/buildroot-runner/scripts/buildroot.ps1 -Action Build -Targets dosbox-x-kiosk-rebuild,all
    pwsh -File .agents/skills/buildroot-runner/scripts/buildroot.ps1 -Action BootTest
    pwsh -File .agents/skills/buildroot-runner/scripts/buildroot.ps1 -Action PowerCutTest -Cycles 10
    pwsh -File .agents/skills/buildroot-runner/scripts/buildroot.ps1 -Action FirstRunTest
#>
param(
    [Parameter(Mandatory = $true)]
    [ValidateSet('Check', 'Sync', 'Defconfig', 'Build', 'BootTest', 'PowerCutTest', 'FirstRunTest', 'Test')]
    [string]$Action,
    # make targets for -Action Build (default: the whole image)
    [string[]]$Targets = @(),
    # log name under ~/br-logs in WSL
    [string]$LogName = 'build',
    # Buildroot output dir; relative paths are under the WSL home
    [string]$Output = 'br-out',
    [int]$Jobs = 4,
    # gtest filter for -Action Test
    [string]$Filter = 'Kiosk*',
    # boot-test wait in seconds
    [int]$Wait = 300,
    # power-cut cycles for -Action PowerCutTest
    [int]$Cycles = 10,
    # Windows directory for the test outputs (boot test: serial.log, session.log, screen.png;
    # power-cut test: results.txt, session.log, serial-<n>.log); default per action
    [string]$ResultDir = ''
)

$ErrorActionPreference = 'Stop'
# pwsh -File passes "a,b" as one string, not an array: split targets on commas ourselves
$Targets = @($Targets | ForEach-Object { $_ -split ',' } | Where-Object { $_ })
$RepoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..\..\..\..')).Path

function ConvertTo-WslPath([string]$WinPath) {
    $p = (& wsl.exe -e wslpath -a ($WinPath -replace '\\', '/')) -replace "`0", ''
    if ($LASTEXITCODE -ne 0 -or -not $p) { throw "wslpath failed for $WinPath (is WSL installed?)" }
    return $p.Trim()
}

$script:WslExit = 0
function Invoke-WslBuildroot([string[]]$ScriptArgs) {
    $script = ConvertTo-WslPath (Join-Path $PSScriptRoot 'wsl-buildroot.sh')
    & wsl.exe -e env "BR_OUT=$Output" "BR_JOBS=$Jobs" sh $script @ScriptArgs |
        ForEach-Object { Write-Host ($_ -replace "`0", '') }
    $script:WslExit = $LASTEXITCODE
}

# Windows git normalises the CRLF working copy; Linux git on /mnt/c would not. The patch
# format is pinned against user diff config (textconv, prefixes, colour, external diff).
function New-SyncPatch {
    $patch = Join-Path ([System.IO.Path]::GetTempPath()) "kiosk-buildroot-sync-$PID.patch"
    & git -C $RepoRoot diff --binary --no-color --no-ext-diff --no-textconv `
        --src-prefix=a/ --dst-prefix=b/ HEAD "--output=$patch"
    if ($LASTEXITCODE -ne 0) { throw 'git diff failed' }
    $untracked = & git -C $RepoRoot ls-files --others --exclude-standard |
        Where-Object { $_ -notmatch '\.(zip|exe|7z|iso|img)$' }
    if ($untracked) {
        Write-Host "NOT SYNCED (untracked; 'git add -N' them to include):"
        $untracked | ForEach-Object { Write-Host "  $_" }
    }
    return $patch
}

switch ($Action) {
    'Check' { Invoke-WslBuildroot @('check') }
    'Sync' {
        $patch = New-SyncPatch
        Invoke-WslBuildroot @('sync', (ConvertTo-WslPath $RepoRoot), (ConvertTo-WslPath $patch))
        Remove-Item -LiteralPath $patch -ErrorAction SilentlyContinue
    }
    'Test' {
        $patch = New-SyncPatch
        Invoke-WslBuildroot @('native-test', (ConvertTo-WslPath $RepoRoot), (ConvertTo-WslPath $patch), $Filter)
        Remove-Item -LiteralPath $patch -ErrorAction SilentlyContinue
    }
    'Defconfig' { Invoke-WslBuildroot @('defconfig') }
    'Build' { Invoke-WslBuildroot (@('build', $LogName) + $Targets) }
    'BootTest' {
        if (-not $ResultDir) { $ResultDir = Join-Path ([System.IO.Path]::GetTempPath()) 'kiosk-boot-test' }
        New-Item -ItemType Directory -Force -Path $ResultDir | Out-Null
        Invoke-WslBuildroot @('boot-test', (ConvertTo-WslPath $ResultDir), "$Wait")
        Write-Host "RESULTS (exit $script:WslExit): $ResultDir"
    }
    'FirstRunTest' {
        if (-not $ResultDir) { $ResultDir = Join-Path ([System.IO.Path]::GetTempPath()) 'kiosk-firstrun-test' }
        New-Item -ItemType Directory -Force -Path $ResultDir | Out-Null
        Invoke-WslBuildroot @('firstrun-test', (ConvertTo-WslPath $ResultDir))
        Write-Host "RESULTS (exit $script:WslExit): $ResultDir"
    }
    'PowerCutTest' {
        if (-not $ResultDir) { $ResultDir = Join-Path ([System.IO.Path]::GetTempPath()) 'kiosk-powercut-test' }
        New-Item -ItemType Directory -Force -Path $ResultDir | Out-Null
        Invoke-WslBuildroot @('powercut-test', (ConvertTo-WslPath $ResultDir), "$Cycles")
        Write-Host "RESULTS (exit $script:WslExit): $ResultDir"
    }
}
exit $script:WslExit
