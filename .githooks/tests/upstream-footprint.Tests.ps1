<#
.SYNOPSIS
    Tests for .githooks/upstream-footprint.ps1. Plain script (no Pester); runs under Windows
    PowerShell 5.1 and pwsh. Each case builds a scratch git repository with a "base" commit,
    stages edits, and runs the check in a child process of the same shell.
    Exit code 0 when every check passes.
#>
$ErrorActionPreference = "Stop"
$script:failures = 0
$checker = Join-Path (Split-Path $PSScriptRoot -Parent) "upstream-footprint.ps1"
$shell = (Get-Process -Id $PID).Path
$scratchRoot = Join-Path ([IO.Path]::GetTempPath()) ("footprint-tests-" + [Guid]::NewGuid().ToString("N"))
New-Item -ItemType Directory -Path $scratchRoot | Out-Null
$utf8 = New-Object System.Text.UTF8Encoding($false)

function Assert-True([bool]$Condition, [string]$Message, [string]$Detail = "") {
    if ($Condition) {
        Write-Host "  PASS  $Message" -ForegroundColor Green
    } else {
        Write-Host "  FAIL  $Message" -ForegroundColor Red
        if ($Detail) { Write-Host ($Detail -replace '(?m)^', '        ') }
        $script:failures++
    }
}

function Invoke-Git([string]$Repo, [string[]]$GitArgs) {
    $eap = $ErrorActionPreference; $ErrorActionPreference = "Continue"
    $out = & git -C $Repo @GitArgs 2>&1
    $ErrorActionPreference = $eap
    if ($LASTEXITCODE -ne 0) { throw "git $($GitArgs -join ' ') failed: $out" }
    return $out
}

$latin1 = [Text.Encoding]::GetEncoding(28591)
# Content starting with "@latin1" is written byte for byte (each char one byte), else as UTF-8
function Write-RepoFile([string]$Repo, [string]$Path, [string]$Content) {
    $full = Join-Path $Repo $Path
    New-Item -ItemType Directory -Force -Path (Split-Path $full -Parent) | Out-Null
    if ($Content.StartsWith("@latin1")) {
        [IO.File]::WriteAllBytes($full, $latin1.GetBytes($Content.Substring(7)))
    } else {
        [IO.File]::WriteAllBytes($full, $utf8.GetBytes($Content))
    }
}

# Builds a repo whose first commit holds $Base, stages $Staged (path -> content, $null deletes),
# writes $Allow to the allowlist and runs the checker. Returns exit code and output.
# $GitConfig: extra repo config; $Unstaged: working-tree edits left unstaged. With $Allow empty and
# -UseRepoAllowlist (or $Unstaged set), the checker runs with its default (the repo's own) allowlist.
# $Committed: files committed after the base (HEAD differs from the base) before $Staged is staged.
function Invoke-Case([string]$Name, [hashtable]$Base, [hashtable]$Staged, [string]$Allow = "", [string[]]$Mode = @("-Staged"),
                     [hashtable]$GitConfig = @{}, [hashtable]$Unstaged = @{}, [switch]$UseRepoAllowlist, [hashtable]$Committed = @{}) {
    $repo = Join-Path $scratchRoot $Name
    New-Item -ItemType Directory -Path $repo | Out-Null
    Invoke-Git $repo @("init", "-q") | Out-Null
    Invoke-Git $repo @("config", "core.autocrlf", "false") | Out-Null
    foreach ($k in $GitConfig.Keys) { Invoke-Git $repo @("config", $k, $GitConfig[$k]) | Out-Null }
    Invoke-Git $repo @("config", "user.email", "test@example.invalid") | Out-Null
    Invoke-Git $repo @("config", "user.name", "test") | Out-Null
    foreach ($k in $Base.Keys) { Write-RepoFile $repo $k $Base[$k] }
    Invoke-Git $repo @("add", "-A") | Out-Null
    Invoke-Git $repo @("commit", "-q", "-m", "base") | Out-Null
    $baseSha = (Invoke-Git $repo @("rev-parse", "HEAD")) | Select-Object -First 1
    if ($Committed.Count -gt 0) {
        foreach ($k in $Committed.Keys) { Write-RepoFile $repo $k $Committed[$k] }
        Invoke-Git $repo @("add", "-A") | Out-Null
        Invoke-Git $repo @("commit", "-q", "--no-verify", "-m", "work") | Out-Null
    }
    foreach ($k in $Staged.Keys) {
        if ($null -eq $Staged[$k]) {
            Invoke-Git $repo @("rm", "-q", $k) | Out-Null
        } else {
            Write-RepoFile $repo $k $Staged[$k]
            Invoke-Git $repo @("add", $k) | Out-Null
        }
    }
    foreach ($k in $Unstaged.Keys) { Write-RepoFile $repo $k $Unstaged[$k] }
    $allowArgs = @()
    if (-not $UseRepoAllowlist -and $Unstaged.Count -eq 0) {
        $allowPath = Join-Path $repo "allow.txt"
        [IO.File]::WriteAllBytes($allowPath, $utf8.GetBytes($Allow))
        $allowArgs = @("-Allowlist", $allowPath)
    }

    $eap = $ErrorActionPreference; $ErrorActionPreference = "Continue"
    Push-Location $repo
    try {
        $out = & $shell -NoProfile -ExecutionPolicy Bypass -File $checker @Mode -Base $baseSha @allowArgs 2>&1 | Out-String
        $code = $LASTEXITCODE
    } finally {
        Pop-Location
        $ErrorActionPreference = $eap
    }
    return [pscustomobject]@{ ExitCode = $code; Output = $out }
}

$nl = "`n"
$upstreamC = "int a;$nl" + "int b;$nl" + "int c;$nl"

try {
    Write-Host "upstream-footprint checks ($(Split-Path $shell -Leaf))"

    # --- Passing cases ---
    $r = Invoke-Case "guarded" @{ "src/a.cpp" = $upstreamC } @{
        "src/a.cpp" = "int a;$nl#if defined(C_KIOSK)${nl}int kiosk;$nl#endif${nl}int b;${nl}int c;$nl" }
    Assert-True ($r.ExitCode -eq 0) "a block inside #if defined(C_KIOSK) passes" $r.Output

    $r = Invoke-Case "ifdef-and-bare" @{ "src/a.cpp" = $upstreamC } @{
        "src/a.cpp" = "int a;$nl#ifdef C_KIOSK${nl}int k1;$nl#endif$nl#if C_KIOSK${nl}int k2;$nl#endif${nl}int b;${nl}int c;$nl" }
    Assert-True ($r.ExitCode -eq 0) "#ifdef C_KIOSK and #if C_KIOSK blocks pass" $r.Output

    $r = Invoke-Case "else-keeps-upstream" @{ "src/a.cpp" = $upstreamC } @{
        "src/a.cpp" = "int a;$nl#if defined(C_KIOSK)${nl}int kb;$nl#else${nl}int b;$nl#endif${nl}int c;$nl" }
    Assert-True ($r.ExitCode -eq 0) "upstream lines kept in the #else of a kiosk #if pass" $r.Output

    $chainBase = "#if defined(X)${nl}int x;$nl#else${nl}int y;$nl#endif$nl"
    $r = Invoke-Case "elif-branch" @{ "src/a.h" = $chainBase } @{
        "src/a.h" = "#if defined(X)${nl}int x;$nl#elif defined(C_KIOSK) && defined(C_SDL2)${nl}int k;$nl#else${nl}int y;$nl#endif$nl" }
    Assert-True ($r.ExitCode -eq 0) "a kiosk #elif branch inside an upstream #if chain passes" $r.Output

    $r = Invoke-Case "elif-after-kiosk" @{ "src/a.h" = "#if defined(X)${nl}int x;$nl#endif$nl" } @{
        "src/a.h" = "#if defined(C_KIOSK) && defined(C_OPENGL)${nl}int k;$nl#elif defined(X)${nl}int x;$nl#endif$nl" }
    Assert-True ($r.ExitCode -eq 0) "an upstream #elif after a kiosk #if becomes the #if" $r.Output

    $r = Invoke-Case "nested" @{ "src/a.cpp" = $upstreamC } @{
        "src/a.cpp" = "int a;$nl#if defined(C_KIOSK)$nl#if defined(_WIN32)${nl}int w;$nl#else${nl}int p;$nl#endif$nl#endif${nl}int b;${nl}int c;$nl" }
    Assert-True ($r.ExitCode -eq 0) "a nested #if inside a kiosk block passes" $r.Output

    $r = Invoke-Case "makefile" @{ "src/Makefile.am" = "SUBDIRS = a${nl}LDADD = x$nl" } @{
        "src/Makefile.am" = "SUBDIRS = a${nl}if C_KIOSK${nl}SUBDIRS += kiosk${nl}endif${nl}LDADD = x$nl" }
    Assert-True ($r.ExitCode -eq 0) "a Makefile.am 'if C_KIOSK' block passes" $r.Output

    $r = Invoke-Case "allowlisted" @{ "src/a.cpp" = $upstreamC } @{
        "src/a.cpp" = "int a;${nl}int b2;${nl}int c;$nl" } ("# upstream fix$nl" + "src/a.cpp`t-`tint b;$nl" + "src/a.cpp`t+`tint b2;$nl")
    Assert-True ($r.ExitCode -eq 0) "an allowlisted change passes" $r.Output

    $r = Invoke-Case "allowlisted-tabs" @{ "src/a.cpp" = $upstreamC } @{
        "src/a.cpp" = "int a;$nl`t`tint indented;${nl}int b;${nl}int c;$nl" } ("src/a.cpp`t+`t`t`tint indented;$nl")
    Assert-True ($r.ExitCode -eq 0) "an allowlisted line that starts with tabs passes" $r.Output

    $r = Invoke-Case "nostrip" @{ "vs/config.h" = "#define A 1$nl" } @{
        "vs/config.h" = "#define A 1$nl#if !defined(C_KIOSK) && defined(C_SDL2)$nl#define C_KIOSK 1$nl#endif$nl" } (
        "nostrip`tvs/config.h$nl" + "vs/config.h`t+`t#if !defined(C_KIOSK) && defined(C_SDL2)$nl" +
        "vs/config.h`t+`t#define C_KIOSK 1$nl" + "vs/config.h`t+`t#endif$nl")
    Assert-True ($r.ExitCode -eq 0) "a nostrip file whose added lines are allowlisted passes" $r.Output

    $r = Invoke-Case "new-file" @{ "src/a.cpp" = $upstreamC } @{ "src/kiosk/new.cpp" = "int anything;$nl" }
    Assert-True ($r.ExitCode -eq 0) "a file that is not in the base commit is ignored" $r.Output

    $r = Invoke-Case "vcxproj" @{ "vs/dosbox-x.vcxproj" = "<a/>$nl" } @{ "vs/dosbox-x.vcxproj" = "<a/>$nl<b/>$nl" }
    Assert-True ($r.ExitCode -eq 0) "vs/*.vcxproj is left to Rule 3" $r.Output

    # --- Failing cases ---
    $r = Invoke-Case "unguarded" @{ "src/a.cpp" = $upstreamC } @{ "src/a.cpp" = "int a;${nl}int sneaky;${nl}int b;${nl}int c;$nl" }
    Assert-True ($r.ExitCode -ne 0 -and $r.Output -match "src/a\.cpp:2" -and $r.Output -match "sneaky") "an unguarded added line fails, naming file and line" $r.Output

    $r = Invoke-Case "removed" @{ "src/a.cpp" = $upstreamC } @{ "src/a.cpp" = "int a;${nl}int c;$nl" }
    Assert-True ($r.ExitCode -ne 0 -and $r.Output -match "src/a\.cpp" -and $r.Output -match "int b;") "a removed upstream line fails" $r.Output

    $r = Invoke-Case "guarded-removal" @{ "src/a.cpp" = $upstreamC } @{ "src/a.cpp" = "int a;$nl#if defined(C_KIOSK)${nl}int b;$nl#endif${nl}int c;$nl" }
    Assert-True ($r.ExitCode -ne 0 -and $r.Output -match "int b;") "moving an upstream line into a kiosk-only block fails" $r.Output

    $r = Invoke-Case "eol-churn" @{ "src/a.cpp" = $upstreamC } @{ "src/a.cpp" = "int a;${nl}int b;`r${nl}int c;$nl" }
    Assert-True ($r.ExitCode -ne 0 -and $r.Output -match "line ending") "a line that differs only by CRLF/LF fails" $r.Output

    $allowOnce = "src/a.cpp`t+`tint extra;$nl"
    $r = Invoke-Case "allow-twice" @{ "src/a.cpp" = $upstreamC } @{ "src/a.cpp" = "int a;${nl}int extra;${nl}int b;${nl}int extra;${nl}int c;$nl" } $allowOnce
    Assert-True ($r.ExitCode -ne 0 -and $r.Output -match "src/a\.cpp:4") "an allowlisted line used twice fails on the second use" $r.Output

    $r = Invoke-Case "allow-other-file" @{ "src/a.cpp" = $upstreamC; "src/b.cpp" = $upstreamC } @{ "src/b.cpp" = "int a;${nl}int extra;${nl}int b;${nl}int c;$nl" } $allowOnce
    Assert-True ($r.ExitCode -ne 0 -and $r.Output -match "src/b\.cpp:2") "an allowlist entry for another file does not apply" $r.Output

    foreach ($guard in @("#if !defined(C_KIOSK)", "#if defined(C_KIOSK) || defined(X)", "#ifndef C_KIOSK")) {
        $r = Invoke-Case ("unsupported-" + [Guid]::NewGuid().ToString("N").Substring(0, 6)) @{ "src/a.cpp" = $upstreamC } @{
            "src/a.cpp" = "int a;$nl$guard${nl}int k;$nl#endif${nl}int b;${nl}int c;$nl" }
        Assert-True ($r.ExitCode -ne 0 -and $r.Output -match "unsupported") "an unsupported guard '$guard' fails" $r.Output
    }

    # Conditions that look like kiosk guards but are true without C_KIOSK (PR review)
    foreach ($guard in @("#if !(defined(C_SDL2) && defined(C_KIOSK))", "#if 0 == (defined(X) && defined(C_KIOSK))",
                         "#if defined(C_KIOSK) && defined(A) || defined(B)", "#if defined(C_KIOSK) ? 0 : 1")) {
        $r = Invoke-Case ("truthy-" + [Guid]::NewGuid().ToString("N").Substring(0, 6)) @{ "src/a.cpp" = $upstreamC } @{
            "src/a.cpp" = "int a;$nl$guard${nl}int k;$nl#endif${nl}int b;${nl}int c;$nl" }
        Assert-True ($r.ExitCode -ne 0) "a condition true without C_KIOSK, '$guard', is not stripped" $r.Output
    }
    $r = Invoke-Case "nested-parens" @{ "src/a.cpp" = $upstreamC } @{
        "src/a.cpp" = "int a;$nl#if (defined(X) && (defined(C_KIOSK))) && (Y >= 2)${nl}int k;$nl#endif${nl}int b;${nl}int c;$nl" }
    Assert-True ($r.ExitCode -eq 0) "a parenthesised conjunction containing defined(C_KIOSK) is stripped" $r.Output

    $r = Invoke-Case "continued-guard" @{ "src/a.cpp" = $upstreamC } @{
        "src/a.cpp" = "int a;$nl#if defined(C_KIOSK) && \$nl    0 || 1${nl}int evil;$nl#endif${nl}int b;${nl}int c;$nl" }
    Assert-True ($r.ExitCode -ne 0) "a guard continued with a backslash fails" $r.Output

    $r = Invoke-Case "continued-comment" @{ "src/a.cpp" = $upstreamC } @{
        "src/a.cpp" = "int a;$nl// note \$nl#if defined(C_KIOSK)${nl}int evil;$nl// \$nl#endif${nl}int b;${nl}int c;$nl" }
    Assert-True ($r.ExitCode -ne 0 -and $r.Output -match "evil") "a guard hidden by a continued // comment fails" $r.Output

    $commented = "int a;$nl/*${nl}old notes$nl*/${nl}int b;${nl}int c;$nl"
    $r = Invoke-Case "guard-in-comment" @{ "src/a.cpp" = $commented } @{
        "src/a.cpp" = "int a;$nl/*$nl#if defined(C_KIOSK)$nl*/ int evil; /*$nl#endif${nl}old notes$nl*/${nl}int b;${nl}int c;$nl" }
    Assert-True ($r.ExitCode -ne 0 -and $r.Output -match "evil") "directive-like lines inside a /* */ comment are not guards" $r.Output

    $r = Invoke-Case "lowercase-guard" @{ "src/a.cpp" = $upstreamC } @{
        "src/a.cpp" = "int a;$nl#ifdef c_kiosk${nl}int k;$nl#endif${nl}int b;${nl}int c;$nl" }
    Assert-True ($r.ExitCode -ne 0) "#ifdef c_kiosk (another macro) is not a kiosk guard" $r.Output

    # Diff lines that look like headers, binary files, stale allowlist entries, non-UTF-8 and quoted paths
    $r = Invoke-Case "dashes" @{ "README.md" = "Title${nl}---${nl}text$nl" } @{ "README.md" = "Title${nl}text$nl" }
    Assert-True ($r.ExitCode -ne 0 -and $r.Output -match "---") "a removed line that starts with -- fails" $r.Output

    $r = Invoke-Case "plusplus" @{ "src/a.cpp" = $upstreamC } @{ "src/a.cpp" = "int a;$nl++x;${nl}int b;${nl}int c;$nl" }
    Assert-True ($r.ExitCode -ne 0 -and $r.Output -match "\+\+x") "an added line that starts with ++ fails" $r.Output

    $bin = [string][char]0 + "binary" + [char]0
    $r = Invoke-Case "binary" @{ "res/icon.bin" = $bin } @{ "res/icon.bin" = $bin + "x" }
    Assert-True ($r.ExitCode -ne 0 -and $r.Output -match "icon\.bin") "a changed upstream binary file fails" $r.Output

    $r = Invoke-Case "stale-allow" @{ "src/a.cpp" = $upstreamC } @{ "src/a.cpp" = "int a;$nl#if defined(C_KIOSK)${nl}int k;$nl#endif${nl}int b;${nl}int c;$nl" } (
        "src/a.cpp`t+`tint gone;$nl") @("-All")
    Assert-True ($r.ExitCode -ne 0 -and $r.Output -match "stale|unused") "-All reports an allowlist entry nothing uses" $r.Output

    $sjisBase = "int a;$nl// " + [char]0x93 + [char]0xFA + "$nl" + "int b;$nl"
    $sjisNew = "int a;$nl// " + [char]0x93 + [char]0xFA + "$nl#if defined(C_KIOSK)${nl}int k;$nl#endif${nl}int b;$nl"
    $r = Invoke-Case "non-utf8" @{ "src/sjis.cpp" = "@latin1" + $sjisBase } @{ "src/sjis.cpp" = "@latin1" + $sjisNew }
    Assert-True ($r.ExitCode -eq 0) "a non-UTF-8 upstream file with a guarded block passes" $r.Output

    $accented = "src/" + [char]0xE9 + "t" + [char]0xE9 + ".cpp"
    $r = Invoke-Case "quoted-path" @{ $accented = $upstreamC } @{ $accented = "int a;${nl}int sneaky;${nl}int b;${nl}int c;$nl" }
    Assert-True ($r.ExitCode -ne 0 -and $r.Output -match "sneaky") "a changed upstream file with a non-ASCII name is checked" $r.Output

    # PR #30 review
    $raw = "int a;${nl}const char* s = R`"(${nl}text$nl)`";${nl}int b;${nl}int c;$nl"
    $r = Invoke-Case "raw-string" @{ "src/a.cpp" = $raw } @{
        "src/a.cpp" = "int a;${nl}const char* s = R`"(${nl}#if defined(C_KIOSK)$nl)`"; int evil; const char* t = R`"(${nl}#endif${nl}text$nl)`";${nl}int b;${nl}int c;$nl" }
    Assert-True ($r.ExitCode -ne 0 -and $r.Output -match "evil") "directive-like lines inside a raw string literal are not guards" $r.Output

    $r = Invoke-Case "raw-string-delim" @{ "src/a.cpp" = $raw } @{
        "src/a.cpp" = "int a;${nl}const char* s = R`"(${nl}text$nl)`";$nl#if defined(C_KIOSK)${nl}const char* k = R`"x(${nl})`" not the end$nl)x`";$nl#endif${nl}int b;${nl}int c;$nl" }
    Assert-True ($r.ExitCode -eq 0) "a raw string with a delimiter inside a kiosk block is stripped with it" $r.Output

    $r = Invoke-Case "case-change" @{ "src/a.cpp" = $upstreamC } @{ "src/a.cpp" = "int a;${nl}int B;${nl}int c;$nl" } (
        "src/a.cpp`t-`tint b;$nl" + "src/a.cpp`t+`tint B;$nl")
    Assert-True ($r.ExitCode -eq 0) "an allowlisted case-only change is not taken for line-ending churn" $r.Output

    $r = Invoke-Case "ext-diff" @{ "src/a.cpp" = $upstreamC } @{ "src/a.cpp" = "int a;${nl}int sneaky;${nl}int b;${nl}int c;$nl" } "" @("-Staged") @{ "diff.external" = "true" }
    Assert-True ($r.ExitCode -ne 0 -and $r.Output -match "sneaky") "a configured external diff driver does not hide a change" $r.Output

    # The allowlist is not an upstream file (not in the base commit): staged empty, edited but unstaged
    $r = Invoke-Case "index-allowlist" @{ "src/a.cpp" = $upstreamC } @{
        "src/a.cpp" = "int a;${nl}int extra;${nl}int b;${nl}int c;$nl"; ".githooks/upstream-footprint-allow.txt" = "# empty$nl" } "" @("-Staged") @{} @{
        ".githooks/upstream-footprint-allow.txt" = "src/a.cpp`t+`tint extra;$nl" }
    Assert-True ($r.ExitCode -ne 0 -and $r.Output -match "extra") "an unstaged allowlist edit does not authorise a staged change" $r.Output

    $r = Invoke-Case "index-allowlist-staged" @{ "src/a.cpp" = $upstreamC } @{
        "src/a.cpp" = "int a;${nl}int extra;${nl}int b;${nl}int c;$nl"; ".githooks/upstream-footprint-allow.txt" = "src/a.cpp`t+`tint extra;$nl" } "" @("-Staged") @{} @{} -UseRepoAllowlist
    Assert-True ($r.ExitCode -eq 0) "a staged allowlist edit authorises the staged change" $r.Output

    # PR #30 second review
    $r = Invoke-Case "allowlist-only-commit" @{ "src/a.cpp" = $upstreamC } @{ ".githooks/upstream-footprint-allow.txt" = "# emptied$nl" } "" @("-Staged") @{} @{} -UseRepoAllowlist -Committed @{
        "src/a.cpp" = "int a;${nl}int extra;${nl}int b;${nl}int c;$nl"; ".githooks/upstream-footprint-allow.txt" = "src/a.cpp`t+`tint extra;$nl" }
    Assert-True ($r.ExitCode -ne 0 -and $r.Output -match "extra") "a commit that only removes an allowlist entry rechecks the sources" $r.Output

    $r = Invoke-Case "failed-enumeration" @{ "src/a.cpp" = $upstreamC } @{ "src/a.cpp" = "int a;${nl}int sneaky;${nl}int b;${nl}int c;$nl" } "" @("-Staged") @{ "diff.orderFile" = "no-such-order-file" }
    Assert-True ($r.ExitCode -ne 0) "a failed changed-path query is an error, not zero files" $r.Output

    $eight = (1..8 | ForEach-Object { "int a$_;$nl" }) -join ""
    $edited = "int a1;${nl}int X2;${nl}int a3;${nl}int a4;${nl}int a5;${nl}int fresh;${nl}int a6;${nl}int a7;${nl}int a8;$nl"
    $r = Invoke-Case "inter-hunk" @{ "src/a.cpp" = $eight } @{ "src/a.cpp" = $edited } "" @("-Staged") @{ "diff.interHunkContext" = "3" }
    Assert-True ($r.Output -match "src/a\.cpp:6: added outside C_KIOSK: int fresh;") "added lines keep their line numbers with diff.interHunkContext set" $r.Output

    $r = Invoke-Case "deleted" @{ "src/a.cpp" = $upstreamC; "src/b.cpp" = $upstreamC } @{ "src/b.cpp" = $null }
    Assert-True ($r.ExitCode -ne 0 -and $r.Output -match "src/b\.cpp" -and $r.Output -match "deleted") "deleting an upstream file fails" $r.Output

    # --- -All mode: every upstream file changed since the base, staged or not yet committed ---
    $r = Invoke-Case "all-mode" @{ "src/a.cpp" = $upstreamC } @{ "src/a.cpp" = "int a;${nl}int sneaky;${nl}int b;${nl}int c;$nl" } "" @("-All")
    Assert-True ($r.ExitCode -ne 0 -and $r.Output -match "sneaky") "-All checks changed upstream files too" $r.Output
} finally {
    Remove-Item -Recurse -Force $scratchRoot -ErrorAction SilentlyContinue
}

if ($script:failures -gt 0) {
    Write-Host "$($script:failures) check(s) failed." -ForegroundColor Red
    exit 1
}
Write-Host "All upstream-footprint checks passed." -ForegroundColor Green
exit 0
