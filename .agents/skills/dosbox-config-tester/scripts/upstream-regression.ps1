<#
.SYNOPSIS
    Upstream regression check (Phase 9 §9.4): runs the same checks on an upstream baseline build
    and on a HEAD build, without -kiosk-mode, and reports every difference.
.DESCRIPTION
    1. gtest: `-tests` on both builds (HEAD with --gtest_filter=-Kiosk*); the upstream test names
       and results must be identical.
    2. Scripted DOS sessions: each scenario's commands run from a batch file on a mounted host
       folder and write their output to OUT\*.TXT; the outputs must be identical.
    3. Side effects (HEAD only): with LOCALAPPDATA, APPDATA, TEMP and TMP pointed at an empty
       folder, a run creates no DOSBox-Kiosk folder and no kiosk_* file, and logs no "KIOSK:" line.
    Build the baseline from the fork point in a separate worktree, e.g.
        git worktree add C:\code\dosbox-x-base 997f616e0
    and compare like with like (Debug SDL2 against Debug SDL2, Debug against Debug).
    Exit code 0 when nothing differs.
#>
param(
    [Parameter(Mandatory = $true)][string]$BaseExe,
    [Parameter(Mandatory = $true)][string]$HeadExe,
    [string]$Out = "",
    [int]$TimeoutSec = 120,
    [switch]$SkipTests
)

$ErrorActionPreference = "Stop"
$BaseExe = (Resolve-Path -LiteralPath $BaseExe).Path
$HeadExe = (Resolve-Path -LiteralPath $HeadExe).Path
if (-not $Out) { $Out = Join-Path ([IO.Path]::GetTempPath()) ("upstream-regression-" + (Get-Date -Format "yyyyMMdd-HHmmss")) }
# Literal paths throughout (a folder name may contain [ ]), and absolute: dosbox-x runs in other
# folders (the exe's, each scenario's) and is handed these paths
if (-not [IO.Path]::IsPathRooted($Out)) { $Out = Join-Path (Get-Location).ProviderPath $Out }
$Out = [IO.Path]::GetFullPath($Out)
[void][IO.Directory]::CreateDirectory($Out)
$script:differences = New-Object System.Collections.Generic.List[string]

function Format-Arg([string]$a) {
    if ($a -eq "") { return '""' }
    if ($a -notmatch '[\s"]') { return $a }
    return '"' + ($a -replace '(\\*)"', '$1$1\"' -replace '(\\+)$', '$1$1') + '"'
}

# Runs dosbox-x with its output captured; $Env overrides environment variables.
function Invoke-Dosbox([string]$Exe, [string[]]$DosboxArgs, [string]$WorkDir, [hashtable]$Env = @{}, [string]$LogFile) {
    $psi = New-Object System.Diagnostics.ProcessStartInfo
    $psi.FileName = $Exe
    $psi.Arguments = ($DosboxArgs | ForEach-Object { Format-Arg $_ }) -join ' '
    $psi.WorkingDirectory = $WorkDir
    $psi.UseShellExecute = $false
    $psi.RedirectStandardOutput = $true
    $psi.RedirectStandardError = $true
    foreach ($k in $Env.Keys) { $psi.EnvironmentVariables[$k] = $Env[$k] }
    $p = [System.Diagnostics.Process]::Start($psi)
    $stdout = $p.StandardOutput.ReadToEndAsync()
    $stderr = $p.StandardError.ReadToEndAsync()
    if (-not $p.WaitForExit($TimeoutSec * 1000)) {
        try { $p.Kill() } catch {}
        $p.WaitForExit()
        $timedOut = $true
    } else { $timedOut = $false }
    $log = $stdout.Result + "`n" + $stderr.Result
    if ($LogFile) { [IO.File]::WriteAllText($LogFile, $log) }
    return [pscustomobject]@{ ExitCode = $p.ExitCode; TimedOut = $timedOut; Log = $log }
}

function Add-Difference([string]$Text) {
    $script:differences.Add($Text)
    Write-Host "  DIFF  $Text" -ForegroundColor Red
}

# --- 1. gtest ------------------------------------------------------------------------------
function Get-GtestResults([string]$Exe, [string]$Filter, [string]$Name) {
    $xml = Join-Path $Out "$Name-gtest.xml"
    Remove-Item -LiteralPath $xml -Force -ErrorAction SilentlyContinue   # never read a previous run's results
    $dosArgs = @("-tests", "--gtest_output=xml:$xml", "-set", "waitonerror=false", "-fastlaunch", "-exit")
    if ($Filter) { $dosArgs = @("-tests", "--gtest_filter=$Filter") + $dosArgs[1..($dosArgs.Count - 1)] }
    $run = Invoke-Dosbox $Exe $dosArgs (Split-Path $Exe) @{} (Join-Path $Out "$Name-gtest.log")
    $results = @{}
    $hasXml = Test-Path -LiteralPath $xml
    if ($hasXml) {
        $doc = [xml]([IO.File]::ReadAllText($xml))   # not Get-Content: the path may contain [ ]
        foreach ($ts in $doc.testsuites.testsuite) {
            foreach ($tc in $ts.testcase) {
                $status = if ($tc.failure) { "FAIL" } elseif ($tc.skipped -or $tc.status -eq "notrun") { "SKIP" } else { "PASS" }
                $results["$($ts.name).$($tc.name)"] = $status
            }
        }
    }
    return [pscustomobject]@{ Results = $results; Run = $run; HasXml = $hasXml }
}

if (-not $SkipTests) {
    Write-Host "[upstream-regression] gtest"
    $b = Get-GtestResults $BaseExe "" "base"
    $h = Get-GtestResults $HeadExe "-Kiosk*" "head"
    Write-Host "  base: $($b.Results.Count) tests, exit $($b.Run.ExitCode); head: $($h.Results.Count) non-kiosk tests, exit $($h.Run.ExitCode)"
    foreach ($r in @(@("base", $b), @("head", $h))) {
        if ($r[1].Run.TimedOut) { Add-Difference "gtest: the $($r[0]) run timed out after $TimeoutSec s" }
        if (-not $r[1].HasXml) { Add-Difference "gtest: the $($r[0]) run wrote no results (see $Out\$($r[0])-gtest.log)" }
    }
    if ($b.Run.ExitCode -ne $h.Run.ExitCode) { Add-Difference "gtest: exit code base $($b.Run.ExitCode), head $($h.Run.ExitCode)" }
    if ($b.Results.Count -eq 0) { Add-Difference "gtest: the base build ran no tests (see $Out\base-gtest.log)" }
    foreach ($k in ($b.Results.Keys + $h.Results.Keys | Sort-Object -Unique)) {
        $bs = $b.Results[$k]; $hs = $h.Results[$k]
        if ($bs -ne $hs) { Add-Difference "gtest ${k}: base $(if ($bs) { $bs } else { 'absent' }), head $(if ($hs) { $hs } else { 'absent' })" }
    }
}

# --- 2. Scripted DOS sessions ----------------------------------------------------------------
# Each scenario: batch lines (run from C:, the mounted work folder) and extra dosbox-x arguments.
# Outputs avoid volume serials, dates and version strings, which differ between builds and runs,
# and commands that page their output (HELP /ALL waits for a key even when redirected).
# Each run has a time limit, so a command that waits for input shows up as a timeout.
$scenarios = [ordered]@{
    floppy = @{
        Bat = @(
            "IMGMAKE A1.IMG -t fd_1440", "IMGMAKE A2.IMG -t fd_1440",
            "IMGMOUNT A A1.IMG A2.IMG > OUT\MOUNT.TXT",
            "ECHO ONE> A:\ONE.TXT", "COPY A:\ONE.TXT A:\COPY.TXT > NUL",
            "DIR /B A: > OUT\DISK1.TXT",
            "IMGSWAP A > OUT\SWAP1.TXT",
            "ECHO TWO> A:\TWO.TXT", "DIR /B A: > OUT\DISK2.TXT",
            "IMGSWAP A > OUT\SWAP2.TXT",
            "TYPE A:\ONE.TXT > OUT\TYPE.TXT", "DIR /B A: > OUT\DISK1B.TXT",
            "IMGMOUNT A -U > OUT\UNMOUNT.TXT", "DIR /B A: > OUT\AFTER.TXT"
        )
        Args = @()
    }
    hdd = @{
        Bat = @(
            "IMGMAKE HD.IMG -t hd -size 8 > OUT\MAKE.TXT",
            "IMGMOUNT D HD.IMG > OUT\MOUNT.TXT",
            "MD D:\SUB", "ECHO DATA> D:\SUB\FILE.TXT", "COPY D:\SUB\FILE.TXT D:\ROOT.TXT > NUL",
            "DIR /B /S D:\ > OUT\TREE.TXT", "TYPE D:\ROOT.TXT > OUT\TYPE.TXT",
            "DEL D:\ROOT.TXT", "DIR /B D:\ > OUT\AFTERDEL.TXT",
            "IMGMOUNT D -U > OUT\UNMOUNT.TXT"
        )
        Args = @()
    }
    programs = @{
        Bat = @(
            "DIR /B /S Z:\ > OUT\ZDRIVE.TXT",
            "MOUNT > OUT\MOUNTS.TXT", "MOUNT E . > OUT\MOUNTE.TXT", "DIR /B E:\OUT > OUT\MOUNTEDIR.TXT"
        )
        Args = @()
    }
    options = @{
        Bat = @(
            "MEM > OUT\MEM.TXT",
            "CONFIG -get ""dosbox memsize"" > OUT\MEMSIZE.TXT",
            "CONFIG -get ""cpu cycles"" > OUT\CYCLES.TXT",
            "CONFIG -get ""dosbox machine"" > OUT\MACHINE.TXT"
        )
        Args = @("-set", "dosbox memsize=8", "-conf", "EXTRA.CNF")
        Files = @{ "EXTRA.CNF" = "[cpu]`r`ncycles=fixed 1234`r`n" }
    }
}

function Invoke-Scenario([string]$Exe, [string]$Name, [hashtable]$S, [string]$Tag) {
    $work = Join-Path $Out "$Tag-$Name"
    if (Test-Path -LiteralPath $work) { Remove-Item -LiteralPath $work -Recurse -Force }
    [void][IO.Directory]::CreateDirectory((Join-Path $work "OUT"))
    $profileDir = Join-Path $Out "$Tag-$Name-profile"
    if (Test-Path -LiteralPath $profileDir) { Remove-Item -LiteralPath $profileDir -Recurse -Force }
    [void][IO.Directory]::CreateDirectory($profileDir)
    [IO.File]::WriteAllText((Join-Path $work "RUN.BAT"), (($S.Bat + @("")) -join "`r`n"))
    if ($S.Files) { foreach ($f in $S.Files.Keys) { [IO.File]::WriteAllText((Join-Path $work $f), $S.Files[$f]) } }
    $dosArgs = @("-defaultconf", "-nopromptfolder", "-fastlaunch", "-set", "waitonerror=false") + $S.Args +
               @("-c", "MOUNT C ""$work""", "-c", "C:", "-c", "CALL RUN.BAT", "-exit")
    $envOverride = @{ LOCALAPPDATA = $profileDir; APPDATA = $profileDir; TEMP = $profileDir; TMP = $profileDir }
    $run = Invoke-Dosbox $Exe $dosArgs $work $envOverride (Join-Path $Out "$Tag-$Name.log")
    return [pscustomobject]@{ Work = $work; Profile = $profileDir; Run = $run }
}

function Get-NormalisedText([string]$Path, [string]$Work) {
    # Latin-1 keeps every byte distinct (DOS output is code page 437, not UTF-8). Only each run's
    # own work-folder path is replaced (by <WORK>); line endings and spaces are compared as written.
    # Bytes, decoded without BOM detection, so a BOM on one side is a difference
    return [Text.Encoding]::GetEncoding(28591).GetString([IO.File]::ReadAllBytes($Path)).Replace($Work, "<WORK>")
}

# Files and folders (empty ones too) a run left in its profile and work folders, outside its OUT
# folder, relative to each
function Get-LeftoverFiles($Scenario) {
    $list = @()
    $outDir = Join-Path $Scenario.Work "OUT"
    foreach ($root in @($Scenario.Profile, $Scenario.Work)) {
        $list += @(Get-ChildItem -LiteralPath $root -Recurse -Force -ErrorAction SilentlyContinue |
                   Where-Object { $_.FullName -ne $outDir -and $_.FullName -notlike "$outDir\*" } |
                   ForEach-Object { $_.FullName.Substring($root.Length).TrimStart('\') })
    }
    return $list
}

foreach ($name in $scenarios.Keys) {
    Write-Host "[upstream-regression] scenario $name"
    $b = Invoke-Scenario $BaseExe $name $scenarios[$name] "base"
    $h = Invoke-Scenario $HeadExe $name $scenarios[$name] "head"
    foreach ($r in @(@("base", $b), @("head", $h))) {
        if ($r[1].Run.TimedOut) { Add-Difference "${name}: the $($r[0]) run timed out after $TimeoutSec s" }
    }
    if ($b.Run.ExitCode -ne $h.Run.ExitCode) { Add-Difference "${name}: exit code base $($b.Run.ExitCode), head $($h.Run.ExitCode)" }
    $bOut = Join-Path $b.Work "OUT"; $hOut = Join-Path $h.Work "OUT"
    $files = @(Get-ChildItem -LiteralPath $bOut -File | ForEach-Object Name) + @(Get-ChildItem -LiteralPath $hOut -File | ForEach-Object Name) | Sort-Object -Unique
    if ($files.Count -eq 0) { Add-Difference "${name}: neither build wrote any output (see $Out\base-$name.log)" }
    foreach ($f in $files) {
        $bf = Join-Path $bOut $f; $hf = Join-Path $hOut $f
        if (-not (Test-Path -LiteralPath $bf) -or -not (Test-Path -LiteralPath $hf)) { Add-Difference "${name}: OUT\$f only in $(if (Test-Path -LiteralPath $bf) { 'base' } else { 'head' })"; continue }
        $bt = Get-NormalisedText $bf $b.Work; $ht = Get-NormalisedText $hf $h.Work
        if (-not [string]::Equals($bt, $ht, [StringComparison]::Ordinal)) {
            $diff = Compare-Object ($bt -split "`n") ($ht -split "`n") -CaseSensitive | ForEach-Object { "      $(if ($_.SideIndicator -eq '<=') { 'base' } else { 'head' }): $($_.InputObject)" }
            Add-Difference ("${name}: OUT\$f differs`n" + ($diff -join "`n"))
        } else {
            Write-Host "  same  ${name}: OUT\$f"
        }
    }
    # 3. Side effects: any file the HEAD run left (profile or work folder) that the base run did not,
    #    e.g. a DOSBox-Kiosk folder, catalog.db, imgui.ini or dosbox-kiosk-catalog.db
    $baseLeft = Get-LeftoverFiles $b
    foreach ($f in (Get-LeftoverFiles $h)) {
        if ($baseLeft -notcontains $f) { Add-Difference "${name}: the HEAD run left $f, which the base run did not" }
    }
    $kioskLog = @(($h.Run.Log -split "`n") | Where-Object { $_ -match 'KIOSK:' })
    foreach ($line in $kioskLog) { Add-Difference "${name}: the HEAD run logged '$($line.Trim())'" }
}

Write-Host "================================================================="
if ($script:differences.Count -gt 0) {
    Write-Host "[upstream-regression] $($script:differences.Count) difference(s); artefacts in $Out" -ForegroundColor Red
    exit 1
}
Write-Host "[upstream-regression] No differences; artefacts in $Out" -ForegroundColor Green
exit 0
