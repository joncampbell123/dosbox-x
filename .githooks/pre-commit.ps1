<#
.SYNOPSIS
    Pre-commit sanitizer hook for DOSBox-X Kiosk Edition.
.DESCRIPTION
    Enforces header discipline, architecture constraints, and SDL2 exclusion guards
    before any commit is accepted into git.
#>

$ErrorActionPreference = "Stop"

$repoRoot = (git rev-parse --show-toplevel 2>$null)
if ($repoRoot -and (Test-Path $repoRoot)) {
    Set-Location $repoRoot
}

Write-Host "[pre-commit] Checking staged changes against Kiosk architectural constraints..." -ForegroundColor Cyan

# 1. Get staged files (Added, Copied, Modified, Renamed: a rename's destination is new content
#    in its new place, so every rule checks it, and a rename-only commit is never skipped)
$stagedFiles = @(git diff --cached --name-only --diff-filter=ACMR)
if ($stagedFiles.Count -eq 0) {
    # If commit was run with -a, check unstaged modified files as well
    $stagedFiles = @(git diff --name-only --diff-filter=ACMR)
}

if ($stagedFiles.Count -eq 0) {
    Write-Host "[pre-commit] No modified files detected. Skipping checks." -ForegroundColor Green
    exit 0
}

$violations = [System.Collections.Generic.List[string]]::new()

# 2. Rule 1: Header discipline in kiosk .cpp files
# Every .cpp in src/kiosk/ must have #include "config.h" before any other include
foreach ($file in $stagedFiles) {
    if ($file -like "src/kiosk/*.cpp" -or $file -like "src/kiosk/**/*.cpp") {
        $rawIndexContent = git show ":$file" 2>$null
        if ($LASTEXITCODE -eq 0 -and $null -ne $rawIndexContent) {
            $lines = $rawIndexContent -split "`r?`n"
            $firstInclude = $null
            foreach ($line in $lines) {
                $trimmed = $line.Trim()
                if ($trimmed -match '^#\s*include\s*[<"]([^>"]+)[>"]') {
                    $firstInclude = $Matches[1]
                    break
                }
            }
            if (-not $firstInclude) {
                $violations.Add("$file : No header includes found. Expected #include ""config.h"".")
            } elseif ($firstInclude -ne "config.h") {
                $violations.Add("$file : First header included is '$firstInclude', expected 'config.h'. Always include 'config.h' at the top.")
            }
        }
    }
}

# 3. Rule 2: C++14 compliance check in kiosk and tests code
# Reject C++17/C++20 headers (<optional>, <string_view>, <variant>, <filesystem>, <any>)
$forbiddenHeaders = @("optional", "string_view", "variant", "filesystem", "any")
foreach ($file in $stagedFiles) {
    if ($file -like "src/kiosk/*" -or $file -like "src/kiosk/**/*" -or $file -like "tests/kiosk*") {
        $rawIndexContent = git show ":$file" 2>$null
        if ($LASTEXITCODE -eq 0 -and $null -ne $rawIndexContent) {
            $lines = $rawIndexContent -split "`r?`n"
            $lineNum = 0
            foreach ($line in $lines) {
                $lineNum++
                if ($line -match '^\s*#\s*include\s*[<"]([^>"]+)[>"]') {
                    $inc = $Matches[1]
                    if ($forbiddenHeaders -contains $inc) {
                        $violations.Add("$file : Line $lineNum includes forbidden C++17 header '<$inc>'. DOSBox-X Kiosk code must strictly adhere to C++14.")
                    }
                }
            }
        }
    }
}

# 4. Rule 3: Architecture check in vs/dosbox-x.vcxproj
# Kiosk/imgui compilation units must be excluded from non-SDL2 configurations
if ($stagedFiles -contains "vs/dosbox-x.vcxproj") {
    $vcxprojContent = git show ":vs/dosbox-x.vcxproj" 2>$null
    if (-not $vcxprojContent) {
        $vcxprojContent = Get-Content "vs/dosbox-x.vcxproj" -Raw
    }
    $kioskEntries = @(
        "..\src\libs\sqlite3\sqlite3.c",
        "..\src\libs\imgui\imgui.cpp",
        "..\src\libs\imgui\backends\imgui_impl_sdl2.cpp",
        "..\src\kiosk\kiosk_main.cpp",
        "..\src\kiosk\kiosk_db.cpp",
        "..\src\kiosk\ui\kiosk_ui.cpp",
        "..\src\kiosk\machine\archetypes.cpp",
        "..\src\kiosk\machine\config_synthesizer.cpp"
    )
    foreach ($entry in $kioskEntries) {
        if ($vcxprojContent.Contains($entry)) {
            # Find the block for this entry
            $pattern = [regex]::Escape($entry) + "[\s\S]*?</ClCompile>"
            $match = [regex]::Match($vcxprojContent, $pattern)
            if ($match.Success) {
                if ($match.Value -notmatch '<ExcludedFromBuild\s+Condition="!\$\(Configuration\.Contains\(''SDL2''\)\)"\s*>\s*true\s*</ExcludedFromBuild>') {
                    $violations.Add("vs/dosbox-x.vcxproj : '$entry' is missing non-SDL2 exclusion guard (<ExcludedFromBuild Condition=""!`$(Configuration.Contains('SDL2'))"">true</ExcludedFromBuild>).")
                }
            }
        }
    }
}

# 5. Rule 4: Documentation SQL schema & PowerShell quoting lint for docs/Kiosk/*.md
$docFiles = @($stagedFiles | Where-Object { $_ -like "docs/Kiosk/*.md" -and $_ -notlike "*Retrospective.md" })
if ($docFiles.Count -gt 0 -and (Test-Path "src/kiosk/kiosk_db.cpp")) {
    $dbSource = Get-Content "src/kiosk/kiosk_db.cpp" -Raw
    $validTables = [System.Collections.Generic.HashSet[string]]::new([System.StringComparer]::OrdinalIgnoreCase)
    foreach ($m in [regex]::Matches($dbSource, 'CREATE\s+TABLE\s+IF\s+NOT\s+EXISTS\s+([A-Za-z_][A-Za-z0-9_]*)')) {
        [void]$validTables.Add($m.Groups[1].Value)
    }

    foreach ($docFile in $docFiles) {
        $docContent = git show ":$docFile" 2>$null
        if ($LASTEXITCODE -ne 0 -or $null -eq $docContent) { continue }
        $docLines = $docContent -split "`r?`n"
        $inPsBlock = $false
        for ($i = 0; $i -lt $docLines.Count; $i++) {
            $ln = $docLines[$i]
            $lineNo = $i + 1
            if ($ln -match '^\s*```powershell\b') {
                $inPsBlock = $true
                continue
            }
            if ($inPsBlock -and $ln -match '^\s*```\s*$') {
                $inPsBlock = $false
                continue
            }
            if ($inPsBlock) {
                if ($ln -match '(?<!["&])\.\\bin\\x64\\Debug SDL2\\dosbox-x\.exe') {
                    $violations.Add("$docFile : Line $lineNo has unquoted 'Debug SDL2' path in PowerShell block; use '& "".\bin\x64\Debug SDL2\dosbox-x.exe""'.")
                }
                if ($ln -match 'python\s+-c\s+"[^"]*\\"') {
                    $violations.Add("$docFile : Line $lineNo uses backslash-escaped double quotes inside PowerShell python -c; use a single-quoted here-string piped to 'python -'.")
                }
            }
            if ($validTables.Count -gt 0) {
                foreach ($sm in [regex]::Matches($ln, '\b(?:INSERT(?:\s+OR\s+REPLACE)?\s+INTO|DELETE\s+FROM)\s+([A-Za-z_][A-Za-z0-9_]*)\b')) {
                    $tbl = $sm.Groups[1].Value
                    if (-not $validTables.Contains($tbl)) {
                        $violations.Add("$docFile : Line $lineNo references unknown SQLite table '$tbl' (not found in src/kiosk/kiosk_db.cpp).")
                    }
                }
            }
        }
    }
}

# 6. Rule 5: Layering. Kiosk core (everything under src/kiosk/ outside ui/) must not include
# UI headers; it reaches the UI only through KioskFrontend / KioskNotices (kiosk_frontend.h).
# Nor may it include kiosk_main.h, except kiosk_main.* itself: db/services/ingest/machine/fs
# sit below KioskManager and receive KioskContext members instead.
foreach ($file in $stagedFiles) {
    if (($file -like "src/kiosk/*.cpp" -or $file -like "src/kiosk/*.h" -or
         $file -like "src/kiosk/**/*.cpp" -or $file -like "src/kiosk/**/*.h") -and
        $file -notlike "src/kiosk/ui/*") {
        $rawIndexContent = git show ":$file" 2>$null
        if ($LASTEXITCODE -eq 0 -and $null -ne $rawIndexContent) {
            # Translation phases 2 and 3 over the whole file, in that order, so a directive can be
            # split by a backslash continuation (even inside "/*") or by a comment spanning lines:
            #   #include /* dependency          #include /\
            #   */ "../kiosk_main.h"             * dependency */ "../kiosk_main.h"
            # Phase 2: join each backslash-continued line onto the one before it. $spliceStart[k]
            # is the source line on which spliced line k starts, for reporting.
            $spliced = New-Object System.Collections.Generic.List[string]
            $spliceStart = New-Object 'System.Collections.Generic.List[int]'
            $pending = $null
            $srcLine = 0
            foreach ($physical in ((@($rawIndexContent) -join "`n") -replace "`r", '').Split("`n")) {
                $srcLine++
                if ($null -eq $pending) { $pending = ''; $spliceStart.Add($srcLine) }
                if ($physical.EndsWith('\')) {
                    $pending += $physical.Substring(0, $physical.Length - 1)
                    continue
                }
                $spliced.Add($pending + $physical)
                $pending = $null
            }
            if ($null -ne $pending) { $spliced.Add($pending) }  # Last line ends in a backslash
            $text = $spliced -join "`n"
            # Phase 3: a /* */ comment becomes one space, a // comment is dropped, a raw string
            # becomes "", and string and character literals are copied as they are (a "/*" in one
            # is not a comment). Numbers are tokens so that a C++14 digit separator (1'000) is not
            # read as the start of a character literal.
            # $origLine[i] is the source line on which output line i starts.
            $tokens = [regex]::Matches($text,
                '(?<!\w)(?:u8|[uUL])?R"([^()\\\s]{0,16})\([\s\S]*?\)\1"|"(?:\\.|[^"\\\n])*"|(?<![\w.])\.?\d(?:[\w.]|''(?=\w))*|''(?:\\.|[^''\\\n])*''|/\*[\s\S]*?(?:\*/|\z)|//[^\n]*')
            $sb = New-Object System.Text.StringBuilder
            $origLine = New-Object 'System.Collections.Generic.List[int]'
            $origLine.Add($spliceStart[0])
            $cur = 0  # Index into $spliced of the line being read
            $pos = 0
            foreach ($tok in (@($tokens) + $null)) {
                # Copy the text before the token (or the rest of the file), keeping its newlines
                $end = if ($null -ne $tok) { $tok.Index } else { $text.Length }
                $gap = $text.Substring($pos, $end - $pos).Split("`n")
                [void]$sb.Append($gap[0])
                for ($g = 1; $g -lt $gap.Length; $g++) {
                    $cur++
                    [void]$sb.Append("`n").Append($gap[$g])
                    $origLine.Add($spliceStart[$cur])
                }
                if ($null -eq $tok) { break }
                $v = $tok.Value
                $cur += ($v.Length - $v.Replace("`n", '').Length)
                if ($tok.Groups[1].Success) { [void]$sb.Append('""') }  # Raw string
                elseif ($v.StartsWith('/*')) { [void]$sb.Append(' ') }
                elseif ($v[0] -eq '"' -or $v[0] -eq "'" -or $v[0] -eq '.' -or [char]::IsDigit($v[0])) {
                    [void]$sb.Append($v)
                }
                $pos = $tok.Index + $tok.Length
            }
            $lines = $sb.ToString().Split("`n")
            for ($i = 0; $i -lt $lines.Length; $i++) {
                $line = $lines[$i]
                $startNum = $origLine[$i]
                if ($line -match '^\s*(?:#|%:)\s*include\s*["<]([^">]+)[">]') {  # %: is the digraph
                    $inc = $Matches[1]
                    if ($inc -match '(^|[/\\])ui[/\\]') {
                        $violations.Add("$file : Line $startNum includes UI header '$inc'. Kiosk core must not depend on src/kiosk/ui/ (use kiosk_frontend.h).")
                    }
                    # db, services, ingest, machine and fs sit below the manager: they take what
                    # they need (KioskContext members) as parameters instead of calling up into it.
                    if ($inc -match '(^|[/\\])kiosk_main\.h$' -and $file -notlike "src/kiosk/kiosk_main.*") {
                        $violations.Add("$file : Line $startNum includes '$inc'. Only src/kiosk/kiosk_main.* and ui/ may depend on KioskManager (pass KioskContext members instead).")
                    }
                }
            }
        }
    }
}

# 7. Rule 6: Upstream footprint. Files that exist in upstream DOSBox-X (the fork point 997f616e0)
# may differ from it only inside #if defined(C_KIOSK) (Makefile.am: if C_KIOSK), apart from the
# lines in .githooks/upstream-footprint-allow.txt, so non-kiosk builds compile upstream's code.
$footprintOut = @(& "$PSScriptRoot/upstream-footprint.ps1" -Staged)
if ($LASTEXITCODE -ne 0) {
    foreach ($line in $footprintOut) {
        $violations.Add(($line -replace '^\[upstream-footprint\]\s*', ''))
    }
}

# 8. Report results
if ($violations.Count -gt 0) {
    Write-Host "[pre-commit] FAILED: Architectural constraint violations found:" -ForegroundColor Red
    foreach ($v in $violations) {
        Write-Host "  - $v" -ForegroundColor Red
    }
    Write-Host "[pre-commit] Commit aborted. Please remediate findings before committing." -ForegroundColor Red
    exit 1
}

Write-Host "[pre-commit] PASSED: All architectural constraints verified successfully." -ForegroundColor Green
exit 0
