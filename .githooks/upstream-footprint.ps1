<#
.SYNOPSIS
    Checks that upstream DOSBox-X files differ from the fork point only inside C_KIOSK guards.
.DESCRIPTION
    An upstream file is any path that exists in the base commit (default 997f616e0, where this
    fork left upstream). For each changed upstream file, the index version is stripped of its
    C_KIOSK-only code and compared with the base version. Whatever still differs must be listed
    in the allowlist (.githooks/upstream-footprint-allow.txt), which is therefore the complete
    record of what non-kiosk builds compile differently from upstream.

    Stripping:
      .c .cc .cpp .h .hpp  #if/#ifdef/#elif groups whose condition is false without C_KIOSK:
                       `defined(C_KIOSK)`, `defined C_KIOSK` or `C_KIOSK` (exact case), alone or
                       as a top-level `&&` term (parentheses allowed). Any other condition that
                       mentions C_KIOSK (`!`, `||`, `?:`, comparisons around it, a directive
                       continued with `\`) is reported as unsupported. Lines inside /* */
                       comments, or continued from the previous line with `\`, are not
                       directives. An #else after a false #if is kept; an #elif after one
                       becomes the #if.
      Makefile.am      `if C_KIOSK` ... [`else` ...] `endif`
      everything else (configure.ac, .rc, .inc, .m, ...) and paths marked `nostrip` in the
      allowlist: compared as they are, so a guarded block in such a file must be allowlisted.
    Binary files must be unchanged. vs/*.vcxproj and vs/*.vcxproj.filters are skipped
    (pre-commit Rule 3 and the non-SDL2 build cover them). Files are compared byte for byte
    (decoded as Latin-1), so line endings and non-UTF-8 text (Shift-JIS sources) count.

    Allowlist lines: `path<TAB>+|-<TAB>exact line text` (one use each), `nostrip<TAB>path`, and
    `#` comments saying why. An entry that matches nothing is reported, so the list stays exact.

    -Staged  checks the files staged for commit (the pre-commit hook).
    -All     checks every upstream file whose index version differs from the base, and reports
             allowlist entries for files that no longer differ.
    Needs the base commit locally (a shallow clone fails every commit until it is fetched).
    Prints one line per problem and exits 1 if there are any.
#>
param(
    [switch]$Staged,
    [switch]$All,
    [string]$Base = "997f616e0",
    [string]$Allowlist = "",
    [switch]$Suggest
)

$ErrorActionPreference = "Stop"
$utf8 = New-Object System.Text.UTF8Encoding($false)
$latin1 = [System.Text.Encoding]::GetEncoding(28591)   # one char per byte: round-trips any file

# Runs git and returns its exit code and raw stdout bytes (no PowerShell decoding).
function Invoke-GitBytes([string[]]$GitArgs) {
    $psi = New-Object System.Diagnostics.ProcessStartInfo
    $psi.FileName = "git"
    $psi.Arguments = ($GitArgs | ForEach-Object { '"' + ($_ -replace '"', '\"') + '"' }) -join ' '
    $psi.UseShellExecute = $false
    $psi.RedirectStandardOutput = $true
    $psi.RedirectStandardError = $true
    $p = [System.Diagnostics.Process]::Start($psi)
    $ms = New-Object System.IO.MemoryStream
    $errTask = $p.StandardError.ReadToEndAsync()
    $p.StandardOutput.BaseStream.CopyTo($ms)
    $p.WaitForExit()
    $null = $errTask.Result
    return [pscustomobject]@{ ExitCode = $p.ExitCode; Bytes = $ms.ToArray() }
}

function Split-KeepEol([string]$Text) {
    if ($Text.Length -eq 0) { return @() }
    return @([regex]::Split($Text, '(?<=\n)') | Where-Object { $_.Length -gt 0 })
}

# Strips one pair of parentheses that encloses the whole expression.
function Remove-OuterParens([string]$E) {
    $e = $E.Trim()
    while ($e.StartsWith('(') -and $e.EndsWith(')')) {
        $depth = 0; $wraps = $true
        for ($i = 0; $i -lt $e.Length; $i++) {
            if ($e[$i] -eq '(') { $depth++ } elseif ($e[$i] -eq ')') { $depth-- }
            if ($depth -eq 0 -and $i -lt $e.Length - 1) { $wraps = $false; break }
        }
        if (-not $wraps) { break }
        $e = $e.Substring(1, $e.Length - 2).Trim()
    }
    return $e
}

# True when the expression is provably 0 without C_KIOSK: a kiosk term, or a top-level && chain
# with a term that is itself provably 0.
function Test-FalseWithoutKiosk([string]$E) {
    $e = Remove-OuterParens $E
    if ($e -cmatch '^(defined\s*\(\s*C_KIOSK\s*\)|defined\s+C_KIOSK|C_KIOSK)$') { return $true }
    $terms = New-Object System.Collections.Generic.List[string]
    $depth = 0; $start = 0
    for ($i = 0; $i -lt $e.Length; $i++) {
        $c = $e[$i]
        if ($c -eq '(') { $depth++; continue }
        if ($c -eq ')') { $depth--; if ($depth -lt 0) { return $false }; continue }
        if ($depth -ne 0) { continue }
        $two = if ($i + 1 -lt $e.Length) { $e.Substring($i, 2) } else { "" }
        if ($two -eq '||' -or $c -eq '?') { return $false }   # lower precedence than &&
        if ($two -eq '&&') { $terms.Add($e.Substring($start, $i - $start)); $start = $i + 2; $i++ }
    }
    if ($depth -ne 0 -or $terms.Count -eq 0) { return $false }
    $terms.Add($e.Substring($start))
    foreach ($t in $terms) { if (Test-FalseWithoutKiosk $t) { return $true } }
    return $false
}

# 'false' (no code without C_KIOSK), 'opaque' (does not mention C_KIOSK) or 'unsupported'.
function Get-KioskConditionKind([string]$Expr) {
    $e = [regex]::Replace($Expr, '/\*.*?\*/', ' ')
    $e = [regex]::Replace($e, '//.*$', '')
    if ($e -cnotmatch '\bC_KIOSK\b') { return 'opaque' }
    if (Test-FalseWithoutKiosk $e) { return 'false' }
    return 'unsupported'
}

# For C-like sources: per physical line, whether it starts inside a /* */ comment or a raw string
# literal (R"delim(...)delim", which spans lines), and whether it continues the previous line
# (backslash-newline). Ordinary strings and character literals are skipped.
function Get-CLineContext([string[]]$Lines) {
    $inBlock = $false
    $rawEnd = $null           # ")delim\"" while inside a raw string literal
    $prevContinues = $false
    $ctx = New-Object System.Collections.Generic.List[object]
    foreach ($line in $Lines) {
        $body = $line.TrimEnd("`r", "`n")
        $ctx.Add(@{ InComment = ($inBlock -or $null -ne $rawEnd); Continued = $prevContinues })
        $inStr = [char]0
        for ($i = 0; $i -lt $body.Length; $i++) {
            if ($null -ne $rawEnd) {
                $end = $body.IndexOf($rawEnd, $i, [StringComparison]::Ordinal)
                if ($end -lt 0) { break }
                $i = $end + $rawEnd.Length - 1
                $rawEnd = $null
                continue
            }
            $c = $body[$i]
            $next = if ($i + 1 -lt $body.Length) { $body[$i + 1] } else { [char]0 }
            if ($inBlock) {
                if ($c -eq '*' -and $next -eq '/') { $inBlock = $false; $i++ }
                continue
            }
            if ($inStr -ne [char]0) {
                if ($c -eq '\') { $i++; continue }
                if ($c -eq $inStr) { $inStr = [char]0 }
                continue
            }
            if ($c -eq '/' -and $next -eq '*') { $inBlock = $true; $i++; continue }
            if ($c -eq '/' -and $next -eq '/') { break }
            if ($c -eq '"' -and $body.Substring(0, $i) -cmatch '(?<![A-Za-z0-9_])(u8|u|U|L)?R$') {
                $open = $body.IndexOf('(', $i + 1)
                $delim = if ($open -gt $i) { $body.Substring($i + 1, $open - $i - 1) } else { $null }
                if ($null -ne $delim -and $delim.Length -le 16 -and $delim -notmatch '[\s()\\]') {
                    $rawEnd = ')' + $delim + '"'
                    $i = $open
                    continue
                }
            }
            if ($c -eq '"' -or $c -eq "'") { $inStr = $c }
        }
        # Inside a raw string a trailing backslash is data, not a line splice
        $prevContinues = ($null -eq $rawEnd) -and $body.EndsWith('\')
    }
    return $ctx
}

# Returns @{ Lines = kept lines; Map = original line number of each kept line; Problems = ... }
function Remove-KioskCode([string[]]$Lines, [string]$Path, [string]$Style) {
    $kept = New-Object System.Collections.Generic.List[string]
    $map = New-Object System.Collections.Generic.List[int]
    $problems = New-Object System.Collections.Generic.List[string]
    $ctx = if ($Style -eq 'c') { Get-CLineContext $Lines } else { $null }
    # Frame: Kind = 'kiosk' (dropping branches until an #else/#elif) | 'promoted' | 'opaque' | 'dead'
    $stack = New-Object System.Collections.ArrayList
    for ($i = 0; $i -lt $Lines.Count; $i++) {
        $line = $Lines[$i]
        $text = $line.TrimEnd("`r", "`n")
        $lineNo = $i + 1
        $parentLive = $true
        foreach ($f in $stack) { if (-not $f.Taking) { $parentLive = $false } }

        $dir = $null; $expr = ""
        if ($Style -eq 'c' -and -not $ctx[$i].InComment -and -not $ctx[$i].Continued -and
            $text -match '^\s*#\s*(ifdef|ifndef|if|elif|else|endif)\b(.*)$') {
            $dir = $Matches[1]; $expr = $Matches[2]
            if ($text.EndsWith('\')) {
                # A continued directive: classify the whole logical line
                $j = $i
                while ($j + 1 -lt $Lines.Count -and $Lines[$j].TrimEnd("`r", "`n").EndsWith('\')) {
                    $j++; $expr = $expr.TrimEnd('\') + ' ' + $Lines[$j].TrimEnd("`r", "`n")
                }
                if ($expr -cmatch '\bC_KIOSK\b') {
                    $problems.Add("${Path}:${lineNo}: unsupported C_KIOSK condition continued with a backslash; keep a kiosk guard on one line")
                }
            }
        } elseif ($Style -eq 'make' -and $text -match '^(if|else|endif)\b(.*)$') {
            $dir = $Matches[1]; $expr = $Matches[2]
        }

        if ($null -eq $dir) {
            if ($parentLive) { $kept.Add($line); $map.Add($lineNo) }
            continue
        }

        switch ($dir) {
            { $_ -in 'if', 'ifdef', 'ifndef' } {
                if (-not $parentLive) {
                    [void]$stack.Add(@{ Kind = 'dead'; Taking = $false })
                    break
                }
                $kind = 'opaque'
                if ($Style -eq 'make') {
                    if ($expr -cmatch '\bC_KIOSK\b') { $kind = if ($expr -cmatch '^\s*C_KIOSK\s*$') { 'false' } else { 'unsupported' } }
                } elseif ($dir -eq 'ifdef') {
                    if ($expr -cmatch '\bC_KIOSK\b') { $kind = if ($expr -cmatch '^\s*C_KIOSK\b\s*(//.*|/\*.*)?$') { 'false' } else { 'unsupported' } }
                } elseif ($dir -eq 'ifndef') {
                    if ($expr -cmatch '\bC_KIOSK\b') { $kind = 'unsupported' }
                } else {
                    $kind = Get-KioskConditionKind $expr
                }
                if ($kind -eq 'unsupported') {
                    $problems.Add("${Path}:${lineNo}: unsupported C_KIOSK condition '$($text.Trim())'; use #if defined(C_KIOSK), optionally && other terms")
                    $kind = 'opaque'
                }
                if ($kind -eq 'false') {
                    [void]$stack.Add(@{ Kind = 'kiosk'; Taking = $false })
                } else {
                    [void]$stack.Add(@{ Kind = 'opaque'; Taking = $true })
                    $kept.Add($line); $map.Add($lineNo)
                }
            }
            'elif' {
                if ($stack.Count -eq 0) { $problems.Add("${Path}:${lineNo}: #elif without #if"); break }
                $f = $stack[$stack.Count - 1]
                if ($f.Kind -eq 'dead') { break }
                $kind = Get-KioskConditionKind $expr
                if ($kind -eq 'unsupported') {
                    $problems.Add("${Path}:${lineNo}: unsupported C_KIOSK condition '$($text.Trim())'; use #elif defined(C_KIOSK), optionally && other terms")
                    $kind = 'opaque'
                }
                if ($f.Kind -eq 'kiosk') {
                    if ($kind -eq 'false') { $f.Taking = $false; break }
                    # The first live branch of a group whose #if was dropped: it becomes the #if
                    $f.Kind = 'promoted'; $f.Taking = $true
                    $kept.Add([regex]::Replace($line, '^(\s*#\s*)elif', '${1}if')); $map.Add($lineNo)
                } else {
                    if ($kind -eq 'false') { $f.Taking = $false; break }
                    $f.Taking = $true
                    $kept.Add($line); $map.Add($lineNo)
                }
            }
            'else' {
                if ($stack.Count -eq 0) { $problems.Add("${Path}:${lineNo}: else without if"); break }
                $f = $stack[$stack.Count - 1]
                if ($f.Kind -eq 'dead') { break }
                $f.Taking = $true
                if ($f.Kind -ne 'kiosk') { $kept.Add($line); $map.Add($lineNo) }
            }
            'endif' {
                if ($stack.Count -eq 0) { $problems.Add("${Path}:${lineNo}: endif without if"); break }
                $f = $stack[$stack.Count - 1]
                $stack.RemoveAt($stack.Count - 1)
                if ($f.Kind -eq 'opaque' -or $f.Kind -eq 'promoted') { $kept.Add($line); $map.Add($lineNo) }
            }
        }
    }
    if ($stack.Count -gt 0) { $problems.Add("${Path}: unterminated conditional") }
    return @{ Lines = $kept; Map = $map; Problems = $problems }
}

# --- Setup ---
$topRes = Invoke-GitBytes @("rev-parse", "--show-toplevel")
$top = $utf8.GetString($topRes.Bytes).Trim()
if ($topRes.ExitCode -ne 0 -or -not $top) { Write-Output "[upstream-footprint] not inside a git repository"; exit 1 }
# The default allowlist is read from the index, like the files it authorises, so an unstaged
# exception cannot let a commit through; an explicit -Allowlist is read from disk.
$allowRepoPath = ".githooks/upstream-footprint-allow.txt"
$allowName = if ($Allowlist) { Split-Path $Allowlist -Leaf } else { Split-Path $allowRepoPath -Leaf }
if ($Allowlist) {
    $allowText = if (Test-Path $Allowlist) { [IO.File]::ReadAllText($Allowlist, $latin1) } else { "" }
} else {
    $allowRes = Invoke-GitBytes @("cat-file", "blob", ":$allowRepoPath")
    $allowText = if ($allowRes.ExitCode -eq 0) { $latin1.GetString($allowRes.Bytes) } else { "" }
}
if ((Invoke-GitBytes @("cat-file", "-e", "$Base^{commit}")).ExitCode -ne 0) {
    Write-Output "[upstream-footprint] base commit $Base is not available (fetch it, or pass -Base)"
    exit 1
}
if (-not $Staged -and -not $All) { $Staged = $true }

$allow = @{}      # path -> list of @{ Side; Text; Used }
$noStrip = @{}
if ($allowText) {
    # Latin-1 like the files, so an entry matches the file's bytes exactly
    foreach ($raw in ($allowText -split "\r?\n")) {
        if ($raw.Trim().Length -eq 0 -or $raw.TrimStart().StartsWith('#')) { continue }
        $parts = $raw.Split([char[]]@([char]9), 3)   # an explicit array: 5.1 binds (char, int) as two separators
        if ($parts.Count -eq 2 -and $parts[0] -eq 'nostrip') { $noStrip[$parts[1]] = $true; continue }
        if ($parts.Count -ne 3 -or ($parts[1] -ne '+' -and $parts[1] -ne '-')) {
            Write-Output "[upstream-footprint] bad allowlist line: $raw"; exit 1
        }
        if (-not $allow.ContainsKey($parts[0])) { $allow[$parts[0]] = New-Object System.Collections.ArrayList }
        [void]$allow[$parts[0]].Add(@{ Side = $parts[1]; Text = $parts[2]; Used = $false })
    }
}

# Changed paths, NUL-separated so any file name survives: index against HEAD (-Staged) or the base (-All)
function Get-ChangedFields([bool]$AgainstBase) {
    $diffArgs = @("diff", "--cached", "--name-status", "-z", "--no-renames")
    if ($AgainstBase) { $diffArgs += $Base }
    $res = Invoke-GitBytes $diffArgs
    if ($res.ExitCode -ne 0) {
        # An empty list from a failed query would pass everything
        Write-Output "[upstream-footprint] could not list the changed files (git diff exit $($res.ExitCode))"
        exit 1
    }
    return @($utf8.GetString($res.Bytes).Split([char]0) | Where-Object { $_ -ne "" })
}
$fields = Get-ChangedFields ([bool]$All)
# A commit that changes the default allowlist can withdraw an exception that unchanged sources
# still need, so it is checked against every changed upstream file, as -All does
if (-not $All -and -not $Allowlist) {
    for ($n = 0; $n + 1 -lt $fields.Count; $n += 2) {
        if ($fields[$n + 1] -eq $allowRepoPath) { $All = $true; $fields = Get-ChangedFields $true; break }
    }
}

$problems = New-Object System.Collections.Generic.List[string]
$suggestions = New-Object System.Collections.Generic.List[string]
$checkedPaths = @{}
$tmp = Join-Path ([IO.Path]::GetTempPath()) ("upstream-footprint-" + [Guid]::NewGuid().ToString("N"))
New-Item -ItemType Directory -Path $tmp | Out-Null
try {
    for ($n = 0; $n + 1 -lt $fields.Count; $n += 2) {
        $status = $fields[$n]; $path = $fields[$n + 1]
        if ($path -match '^vs/[^/]+\.vcxproj(\.filters)?$') { continue }
        if ((Invoke-GitBytes @("cat-file", "-e", "${Base}:$path")).ExitCode -ne 0) { continue }   # not an upstream file
        $checkedPaths[$path] = $true
        if ($status -eq 'D') { $problems.Add("${path}: upstream file deleted"); continue }

        $baseRes = Invoke-GitBytes @("cat-file", "blob", "${Base}:$path")
        $headRes = Invoke-GitBytes @("cat-file", "blob", ":$path")
        if ($baseRes.ExitCode -ne 0 -or $headRes.ExitCode -ne 0) { $problems.Add("${path}: could not read the base or staged version"); continue }
        $baseBytes = $baseRes.Bytes; $headBytes = $headRes.Bytes
        if ([Array]::IndexOf($baseBytes, [byte]0) -ge 0 -or [Array]::IndexOf($headBytes, [byte]0) -ge 0) {
            $same = ($baseBytes.Length -eq $headBytes.Length) -and (-not (Compare-Object $baseBytes $headBytes -SyncWindow 0))
            if (-not $same) { $problems.Add("${path}: upstream binary file changed") }
            continue
        }

        $lines = Split-KeepEol ($latin1.GetString($headBytes))
        $leaf = Split-Path $path -Leaf
        $style = if ($noStrip.ContainsKey($path)) { 'none' }
                 elseif ($leaf -ceq 'Makefile.am') { 'make' }
                 elseif ($leaf -match '\.(c|cc|cpp|h|hpp)$') { 'c' }
                 else { 'none' }
        if ($style -eq 'none') {
            $stripped = @{ Lines = $lines; Map = @(1..([Math]::Max(1, $lines.Count))); Problems = @() }
        } else {
            $stripped = Remove-KioskCode $lines $path $style
        }
        foreach ($p in $stripped.Problems) { $problems.Add($p) }

        $baseFile = Join-Path $tmp "base"
        $newFile = Join-Path $tmp "new"
        [IO.File]::WriteAllBytes($baseFile, $baseBytes)
        [IO.File]::WriteAllBytes($newFile, $latin1.GetBytes(($stripped.Lines -join '')))
        # No external diff driver or textconv: they could print nothing for files that differ
        $diffRes = Invoke-GitBytes @("-c", "core.autocrlf=false", "diff", "--no-index", "--no-ext-diff", "--no-textconv", "--no-color", "--text", "-U0", "--inter-hunk-context=0", "--", $baseFile, $newFile)
        if ($diffRes.ExitCode -ne 0 -and $diffRes.ExitCode -ne 1) { $problems.Add("${path}: git diff failed (exit $($diffRes.ExitCode))"); continue }
        $diffLines = $latin1.GetString($diffRes.Bytes) -split "`n"
        if ($diffRes.ExitCode -eq 1 -and -not ($diffLines -match '^@@ ')) {
            if (-not ($diffLines -match '^Binary files')) { $problems.Add("${path}: git diff reported a difference but printed no hunks") }
        }

        $removed = New-Object System.Collections.ArrayList
        $added = New-Object System.Collections.ArrayList
        $newLine = 0
        $inHunks = $false
        foreach ($d in $diffLines) {
            if ($d -match '^@@ -\d+(?:,\d+)? \+(\d+)(?:,\d+)? @@') { $newLine = [int]$Matches[1]; $inHunks = $true; continue }
            if (-not $inHunks) {
                if ($d.StartsWith('Binary files')) { $problems.Add("${path}: upstream binary file changed") }
                continue   # header lines (diff, index, ---, +++) come before the first hunk
            }
            if ($d.StartsWith('+')) {
                $orig = if ($newLine -ge 1 -and $newLine -le $stripped.Map.Count) { $stripped.Map[$newLine - 1] } else { $newLine }
                [void]$added.Add(@{ Text = $d.Substring(1); Line = $orig }); $newLine++
            } elseif ($d.StartsWith('-')) {
                [void]$removed.Add(@{ Text = $d.Substring(1) })
            }
        }

        # A removed and an added line with the same text (case included) but different endings:
        # line-ending churn
        foreach ($a in @($added)) {
            $twin = $removed | Where-Object { -not $_.Done -and $_.Text.TrimEnd("`r") -ceq $a.Text.TrimEnd("`r") -and $_.Text -cne $a.Text } | Select-Object -First 1
            if ($twin) {
                $twin.Done = $true; $a.Done = $true
                $problems.Add("${path}:$($a.Line): line ending differs from upstream: $($a.Text.TrimEnd("`r").Trim())")
            }
        }

        $entries = if ($allow.ContainsKey($path)) { $allow[$path] } else { @() }
        foreach ($pair in @(@('+', $added), @('-', $removed))) {
            $side = $pair[0]
            foreach ($x in $pair[1]) {
                if ($x.Done) { continue }
                $text = $x.Text.TrimEnd("`r")
                $entry = $entries | Where-Object { -not $_.Used -and $_.Side -eq $side -and $_.Text -ceq $text } | Select-Object -First 1
                if ($entry) { $entry.Used = $true; continue }
                if ($side -eq '+') {
                    $problems.Add("${path}:$($x.Line): added outside C_KIOSK: $($text.Trim())")
                } else {
                    $problems.Add("${path}: upstream line removed or changed: $($text.Trim())")
                }
                $suggestions.Add("$path`t$side`t$text")
            }
        }
    }
} finally {
    Remove-Item -Recurse -Force $tmp -ErrorAction SilentlyContinue
}

# Allowlist entries that matched nothing: for every checked file, and in -All mode for all files
foreach ($path in $allow.Keys) {
    if (-not $All -and -not $checkedPaths.ContainsKey($path)) { continue }
    foreach ($e in $allow[$path]) {
        if (-not $e.Used) { $problems.Add("${path}: unused allowlist entry ($($e.Side)) '$($e.Text.Trim())'; remove it") }
    }
}

if ($Suggest) { $suggestions | ForEach-Object { Write-Output $_ }; exit 0 }
if ($problems.Count -gt 0) {
    $problems | ForEach-Object { Write-Output "[upstream-footprint] $_" }
    Write-Output "[upstream-footprint] Upstream files may differ from $Base only inside #if defined(C_KIOSK) (Makefile.am: if C_KIOSK). Guard the change, or add it to $allowName (staged) with a comment saying why."
    exit 1
}
Write-Output "[upstream-footprint] OK: $($checkedPaths.Count) upstream file(s) match $Base outside C_KIOSK and the allowlist."
exit 0
