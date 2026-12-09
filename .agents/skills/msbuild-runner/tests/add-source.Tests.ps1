<#
.SYNOPSIS
    Regression test for add-source.ps1: registering a file must insert lines only.
.DESCRIPTION
    Copies the real vs/dosbox-x.vcxproj and .filters into a scratch tree, registers
    a probe .cpp and .h under src/kiosk/ingest/, and checks that:
      - the BOM state of both files is unchanged;
      - the original bytes come back when the inserted lines are removed;
      - each inserted line ends like the line before it (the files mix CRLF and LF);
      - the .cpp gets the non-SDL2 ExcludedFromBuild guard;
      - a missing filter (Sources\kiosk\zz_probe_dir) is declared once, with a GUID;
      - a second run changes no bytes;
      - both files still parse as XML.
    Runs add-source.ps1 in a child process of the same shell, so run this file under
    both Windows PowerShell 5.1 (powershell.exe) and PowerShell 7 (pwsh):
        powershell -ExecutionPolicy Bypass -File .agents/skills/msbuild-runner/tests/add-source.Tests.ps1
        pwsh -File .agents/skills/msbuild-runner/tests/add-source.Tests.ps1
    Exits 0 when every check passes, 1 otherwise.
#>
[CmdletBinding()]
param(
    [string]$RepoRoot = "",
    [switch]$KeepScratch
)

$ErrorActionPreference = "Stop"

# Windows PowerShell 5.1 does not set $PSScriptRoot while binding parameter defaults.
if (-not $RepoRoot) { $RepoRoot = Join-Path $PSScriptRoot "../../../.." }

$RepoRoot = (Resolve-Path $RepoRoot).Path
$addSource = Join-Path $RepoRoot ".agents/skills/msbuild-runner/scripts/add-source.ps1"
$shellExe = (Get-Process -Id $PID).Path
$script:failures = 0

function Assert-True([bool]$Condition, [string]$Message) {
    if ($Condition) {
        Write-Host "  PASS  $Message" -ForegroundColor Green
    } else {
        Write-Host "  FAIL  $Message" -ForegroundColor Red
        $script:failures++
    }
}

function Test-Bom([byte[]]$Bytes) {
    return ($Bytes.Length -ge 3 -and $Bytes[0] -eq 0xEF -and $Bytes[1] -eq 0xBB -and $Bytes[2] -eq 0xBF)
}

# Splits text into lines that keep their terminators, so CRLF and LF stay distinguishable.
function Split-KeepEol([string]$Text) {
    return @([regex]::Split($Text, '(?<=\n)') | Where-Object { $_ -ne "" })
}

function Get-Eol([string]$Line) {
    if ($Line.EndsWith("`r`n")) { return "CRLF" }
    if ($Line.EndsWith("`n")) { return "LF" }
    return "none"
}

# Returns the lines of $New that are not part of $Original, or $null when $Original
# is not a subsequence of $New (i.e. some original line was changed or removed).
function Get-InsertedLines([string[]]$Original, [string[]]$New) {
    $inserted = New-Object System.Collections.Generic.List[object]
    $i = 0
    for ($j = 0; $j -lt $New.Count; $j++) {
        if ($i -lt $Original.Count -and [string]::Equals($New[$j], $Original[$i], [StringComparison]::Ordinal)) {
            $i++
        } else {
            $inserted.Add([pscustomobject]@{ Index = $j; Text = $New[$j] })
        }
    }
    if ($i -ne $Original.Count) { return $null }
    return , $inserted
}

function Invoke-AddSource([string]$File, [string]$Proj, [string]$Filters, [string[]]$Extra = @()) {
    # Windows PowerShell 5.1 turns a child's stderr into a terminating error under "Stop".
    $prevEap = $ErrorActionPreference
    $ErrorActionPreference = "Continue"
    try {
        $out = & $shellExe -NoProfile -ExecutionPolicy Bypass -File $addSource -FilePath $File -VcxprojPath $Proj -FiltersPath $Filters @Extra 2>&1
        $code = $LASTEXITCODE
    } finally {
        $ErrorActionPreference = $prevEap
    }
    $out | ForEach-Object { Write-Host "        | $_" }
    return $code
}

$scratch = Join-Path ([IO.Path]::GetTempPath()) ("add-source-test-" + [guid]::NewGuid().ToString("N"))
$vsDir = Join-Path $scratch "vs"
$probeDir = Join-Path $scratch "src/kiosk/zz_probe_dir"
New-Item -ItemType Directory -Force -Path $vsDir, $probeDir | Out-Null

try {
    $proj = Join-Path $vsDir "dosbox-x.vcxproj"
    $filters = Join-Path $vsDir "dosbox-x.vcxproj.filters"
    Copy-Item (Join-Path $RepoRoot "vs/dosbox-x.vcxproj") $proj
    Copy-Item (Join-Path $RepoRoot "vs/dosbox-x.vcxproj.filters") $filters
    $probeCpp = Join-Path $probeDir "zz_probe.cpp"
    $probeH = Join-Path $probeDir "zz_probe.h"
    Set-Content -Path $probeCpp -Value "// probe"
    Set-Content -Path $probeH -Value "// probe"

    $origProj = [IO.File]::ReadAllBytes($proj)
    $origFilters = [IO.File]::ReadAllBytes($filters)
    $utf8 = New-Object System.Text.UTF8Encoding($false)

    Write-Host "add-source.ps1 under $($PSVersionTable.PSEdition) $($PSVersionTable.PSVersion)"
    $code1 = Invoke-AddSource $probeCpp $proj $filters
    $code2 = Invoke-AddSource $probeH $proj $filters
    Assert-True ($code1 -eq 0 -and $code2 -eq 0) "add-source.ps1 exits 0 for the .cpp and the .h"

    $newProj = [IO.File]::ReadAllBytes($proj)
    $newFilters = [IO.File]::ReadAllBytes($filters)

    foreach ($case in @(
            @{ Name = "vcxproj"; Orig = $origProj; New = $newProj; Expect = 4 },
            @{ Name = "filters"; Orig = $origFilters; New = $newFilters; Expect = 9 })) {
        $name = $case.Name
        Assert-True ((Test-Bom $case.Orig) -eq (Test-Bom $case.New)) "${name}: BOM state unchanged"

        $origLines = Split-KeepEol ($utf8.GetString($case.Orig))
        $newLines = Split-KeepEol ($utf8.GetString($case.New))
        $inserted = Get-InsertedLines $origLines $newLines
        Assert-True ($null -ne $inserted) "${name}: every original line is kept, byte for byte and in order"
        if ($null -eq $inserted) { continue }
        Assert-True ($inserted.Count -eq $case.Expect) "${name}: $($case.Expect) lines inserted (got $($inserted.Count))"

        $eolOk = $true
        foreach ($ins in $inserted) {
            if ($ins.Index -eq 0 -or (Get-Eol $ins.Text) -ne (Get-Eol $newLines[$ins.Index - 1])) { $eolOk = $false }
        }
        Assert-True $eolOk "${name}: each inserted line ends like the line before it"

        # GetString keeps a BOM as U+FEFF, which [xml] rejects (upstream's project files have one)
        $text = $utf8.GetString($case.New).TrimStart([char]0xFEFF)
        $parsed = $true
        try { [void][xml]$text } catch { $parsed = $false }
        Assert-True $parsed "${name}: still parses as XML"
    }

    $projText = $utf8.GetString($newProj)
    Assert-True ($projText -match '(?s)<ClCompile Include="\.\.\\src\\kiosk\\zz_probe_dir\\zz_probe\.cpp">\s*<ExcludedFromBuild Condition="!\$\(Configuration\.Contains\(''SDL2''\)\)">true</ExcludedFromBuild>\s*</ClCompile>') "vcxproj: the .cpp carries the non-SDL2 ExcludedFromBuild guard"
    Assert-True ($projText -match '<ClInclude Include="\.\.\\src\\kiosk\\zz_probe_dir\\zz_probe\.h" />') "vcxproj: the .h is a one-line ClInclude"

    $filtersText = $utf8.GetString($newFilters)
    $decls = [regex]::Matches($filtersText, '(?s)<Filter Include="Sources\\kiosk\\zz_probe_dir">\s*<UniqueIdentifier>\{[0-9a-fA-F-]{36}\}</UniqueIdentifier>\s*</Filter>')
    Assert-True ($decls.Count -eq 1) "filters: Sources\kiosk\zz_probe_dir declared once, with a GUID"
    Assert-True ($filtersText -match '(?s)<ClCompile Include="\.\.\\src\\kiosk\\zz_probe_dir\\zz_probe\.cpp">\s*<Filter>Sources\\kiosk\\zz_probe_dir</Filter>\s*</ClCompile>') "filters: the .cpp is filed under Sources\kiosk\zz_probe_dir"
    Assert-True ($filtersText -match '(?s)<ClInclude Include="\.\.\\src\\kiosk\\zz_probe_dir\\zz_probe\.h">\s*<Filter>Sources\\kiosk\\zz_probe_dir</Filter>\s*</ClInclude>') "filters: the .h is filed under Sources\kiosk\zz_probe_dir"

    $code3 = Invoke-AddSource $probeCpp $proj $filters
    $code4 = Invoke-AddSource $probeH $proj $filters
    $againProj = [IO.File]::ReadAllBytes($proj)
    $againFilters = [IO.File]::ReadAllBytes($filters)
    Assert-True ($code3 -eq 0 -and $code4 -eq 0) "a second run exits 0"
    Assert-True ([Convert]::ToBase64String($againProj) -eq [Convert]::ToBase64String($newProj)) "vcxproj: a second run changes no bytes"
    Assert-True ([Convert]::ToBase64String($againFilters) -eq [Convert]::ToBase64String($newFilters)) "filters: a second run changes no bytes"

    # Nested new folders: each missing level is declared once.
    [IO.File]::WriteAllBytes($proj, $origProj)
    [IO.File]::WriteAllBytes($filters, $origFilters)
    $nestedDir = Join-Path $scratch "src/kiosk/zz_a/zz_b"
    New-Item -ItemType Directory -Force -Path $nestedDir | Out-Null
    $nestedCpp = Join-Path $nestedDir "zz_nested.cpp"
    Set-Content -Path $nestedCpp -Value "// probe"
    $code = Invoke-AddSource $nestedCpp $proj $filters
    $filtersText = $utf8.GetString([IO.File]::ReadAllBytes($filters))
    Assert-True ($code -eq 0) "nested: exits 0"
    Assert-True ([regex]::Matches($filtersText, '<Filter Include="Sources\\kiosk\\zz_a">').Count -eq 1 -and [regex]::Matches($filtersText, '<Filter Include="Sources\\kiosk\\zz_a\\zz_b">').Count -eq 1) "nested: Sources\kiosk\zz_a and Sources\kiosk\zz_a\zz_b declared once each"
    Assert-True ($filtersText -match '(?s)zz_nested\.cpp">\s*<Filter>Sources\\kiosk\\zz_a\\zz_b</Filter>') "nested: the file is filed under the deepest folder"

    # A non-kiosk source: no SDL2 guard, the generic Sources filter.
    [IO.File]::WriteAllBytes($proj, $origProj)
    [IO.File]::WriteAllBytes($filters, $origFilters)
    $miscDir = Join-Path $scratch "src/zz_misc"
    New-Item -ItemType Directory -Force -Path $miscDir | Out-Null
    $miscCpp = Join-Path $miscDir "zz_misc.cpp"
    Set-Content -Path $miscCpp -Value "// probe"
    $code = Invoke-AddSource $miscCpp $proj $filters
    $projText = $utf8.GetString([IO.File]::ReadAllBytes($proj))
    $filtersText = $utf8.GetString([IO.File]::ReadAllBytes($filters))
    Assert-True ($code -eq 0 -and $projText -match '<ClCompile Include="\.\.\\src\\zz_misc\\zz_misc\.cpp" />') "non-kiosk: a one-line ClCompile without the SDL2 guard"
    Assert-True ($filtersText -match '(?s)zz_misc\.cpp">\s*<Filter>Sources</Filter>') "non-kiosk: filed under Sources"

    # -Filter is normalised (slashes, trailing separator).
    [IO.File]::WriteAllBytes($proj, $origProj)
    [IO.File]::WriteAllBytes($filters, $origFilters)
    $code = Invoke-AddSource $probeCpp $proj $filters @("-Filter", "Sources/kiosk/zz_custom/")
    $filtersText = $utf8.GetString([IO.File]::ReadAllBytes($filters))
    Assert-True ($code -eq 0 -and $filtersText -match '<Filter Include="Sources\\kiosk\\zz_custom">' -and $filtersText -notmatch 'zz_custom[\\/]"' -and $filtersText -notmatch 'Sources/') "-Filter: slashes and a trailing separator are normalised"

    # A failure in the filters stage leaves both files untouched.
    [IO.File]::WriteAllBytes($proj, $origProj)
    $brokenFilters = $utf8.GetString($origFilters) -replace '(?s)<ClInclude Include=[^>]*>\s*<Filter>[^<]*</Filter>\s*</ClInclude>\s*', ''
    $brokenBytes = $utf8.GetBytes($brokenFilters)
    [IO.File]::WriteAllBytes($filters, $brokenBytes)
    $code = Invoke-AddSource $probeH $proj $filters
    Assert-True ($code -ne 0) "atomic: a filters file with no ClInclude item to anchor on fails the run"
    Assert-True ([Convert]::ToBase64String([IO.File]::ReadAllBytes($proj)) -eq [Convert]::ToBase64String($origProj)) "atomic: the vcxproj is left untouched"
    Assert-True ([Convert]::ToBase64String([IO.File]::ReadAllBytes($filters)) -eq [Convert]::ToBase64String($brokenBytes)) "atomic: the filters file is left untouched"
} finally {
    if ($KeepScratch) {
        Write-Host "Scratch tree kept at $scratch"
    } else {
        Remove-Item -Recurse -Force $scratch -ErrorAction SilentlyContinue
    }
}

if ($script:failures -gt 0) {
    Write-Host "$($script:failures) check(s) failed." -ForegroundColor Red
    exit 1
}
Write-Host "All add-source.ps1 checks passed." -ForegroundColor Green
exit 0
