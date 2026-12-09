<#
.SYNOPSIS
    Offline tests for fetch-pr-threads.ps1 and resolve-pr-threads.ps1.
.DESCRIPTION
    Puts tests/fake-gh (a gh.cmd test double) first on PATH and runs both scripts in a
    child process of the same shell. Run it under both Windows PowerShell 5.1 and pwsh:
        powershell -ExecutionPolicy Bypass -File .agents/skills/github-pr-review/tests/github-pr-review.Tests.ps1
        pwsh -File .agents/skills/github-pr-review/tests/github-pr-review.Tests.ps1
    Checks:
      - a reply entry with an unknown key (e.g. "reply" instead of "body") rejects the
        whole file before any gh call;
      - an entry without threadId rejects the whole file, so no earlier thread is touched;
      - reply text with non-ASCII characters, quotes, backticks and a Windows path
        reaches gh byte-exact, as BOM-less UTF-8 JSON in a file (not piped on stdin);
      - an entry without "body" only resolves the thread;
      - fetch-pr-threads.ps1 sends its query as a file and prints the thread.
    Exits 0 when every check passes, 1 otherwise.
#>
[CmdletBinding()]
param()

$ErrorActionPreference = "Stop"

$scriptsDir = (Resolve-Path (Join-Path $PSScriptRoot "../scripts")).Path
$fakeGhDir = (Resolve-Path (Join-Path $PSScriptRoot "fake-gh")).Path
$shellExe = (Get-Process -Id $PID).Path
$utf8 = New-Object System.Text.UTF8Encoding($false)
$script:failures = 0

function Assert-True([bool]$Condition, [string]$Message) {
    if ($Condition) {
        Write-Host "  PASS  $Message" -ForegroundColor Green
    } else {
        Write-Host "  FAIL  $Message" -ForegroundColor Red
        $script:failures++
    }
}

$scratch = Join-Path ([IO.Path]::GetTempPath()) ("gh-review-test-" + [guid]::NewGuid().ToString("N"))
New-Item -ItemType Directory -Force -Path $scratch | Out-Null
$savedPath = $env:PATH

# Runs one script against a fresh fake-gh log; returns exit code, output and the logged calls.
# The child's output is read as raw UTF-8 bytes. The console output code page is set to
# 437 (OEM) while the child runs, so a script that leaves its output encoding at the console
# default garbles non-ASCII text, as it would for an agent reading it through a pipe.
function Invoke-WithFakeGh([string]$Script, [string[]]$ScriptArgs, [string]$ResponseJson, [string]$WorkDir = "") {
    $log = Join-Path $scratch ([guid]::NewGuid().ToString("N"))
    New-Item -ItemType Directory -Force -Path $log | Out-Null
    $response = Join-Path $log "response.json"
    [IO.File]::WriteAllText($response, $ResponseJson, $utf8)
    $env:FAKE_GH_LOG = $log
    $env:FAKE_GH_RESPONSE = $response
    $env:PATH = $fakeGhDir + [IO.Path]::PathSeparator + $savedPath

    $argList = @("-NoProfile", "-ExecutionPolicy", "Bypass", "-File", (Join-Path $scriptsDir $Script)) + $ScriptArgs
    $psi = New-Object System.Diagnostics.ProcessStartInfo
    $psi.FileName = $shellExe
    $psi.Arguments = (($argList | ForEach-Object { '"' + ($_ -replace '"', '\"') + '"' }) -join " ")
    $psi.UseShellExecute = $false
    $psi.RedirectStandardOutput = $true
    $psi.RedirectStandardError = $true
    $psi.StandardOutputEncoding = $utf8
    $psi.StandardErrorEncoding = $utf8
    $psi.WorkingDirectory = if ($WorkDir) { $WorkDir } else { (Get-Location).Path }

    $prevConsoleEncoding = $null
    try { $prevConsoleEncoding = [Console]::OutputEncoding; [Console]::OutputEncoding = [Text.Encoding]::GetEncoding(437) } catch { $prevConsoleEncoding = $null }
    try {
        $p = [System.Diagnostics.Process]::Start($psi)
        $stdoutTask = $p.StandardOutput.ReadToEndAsync()
        $stderrTask = $p.StandardError.ReadToEndAsync()
        $p.WaitForExit()
        $code = $p.ExitCode
        $text = $stdoutTask.Result + "`n" + $stderrTask.Result
    } finally {
        if ($null -ne $prevConsoleEncoding) { try { [Console]::OutputEncoding = $prevConsoleEncoding } catch { } }
        $env:PATH = $savedPath
    }
    $calls = @()
    foreach ($f in @(Get-ChildItem -Path $log -Filter "call-*.args" | Sort-Object { [int]($_.BaseName -replace '\D', '') })) {
        $argv = @([IO.File]::ReadAllLines($f.FullName))
        $inputFile = Join-Path $log ($f.BaseName + ".input")
        $bytes = if (Test-Path $inputFile) { [IO.File]::ReadAllBytes($inputFile) } else { $null }
        $calls += , [pscustomobject]@{ Args = $argv; Input = $bytes }
    }
    return [pscustomobject]@{ ExitCode = $code; Output = $text; Calls = $calls }
}

function Write-ActionsFile([string]$Json) {
    $path = Join-Path $scratch ([guid]::NewGuid().ToString("N") + ".json")
    [IO.File]::WriteAllText($path, $Json, $utf8)
    return $path
}

function Get-ApiCalls($Result) {
    return @($Result.Calls | Where-Object { $_.Args.Count -ge 2 -and $_.Args[0] -eq "api" })
}

function Test-InputIsFile($Call) {
    $i = [Array]::IndexOf([string[]]$Call.Args, "--input")
    return ($i -ge 0 -and $i + 1 -lt $Call.Args.Count -and $Call.Args[$i + 1] -ne "-")
}

function Test-NoBom([byte[]]$Bytes) {
    return -not ($Bytes.Length -ge 3 -and $Bytes[0] -eq 0xEF -and $Bytes[1] -eq 0xBB -and $Bytes[2] -eq 0xBF)
}

try {
    Write-Host "github-pr-review scripts under $($PSVersionTable.PSEdition) $($PSVersionTable.PSVersion)"
    $ok = '{"data":{}}'

    # 1. An unknown key is refused before anything is sent.
    $file = Write-ActionsFile '[{"threadId":"PRRT_a","body":"fine","resolve":true},{"threadId":"PRRT_b","reply":"wrong key","resolve":true}]'
    $r = Invoke-WithFakeGh "resolve-pr-threads.ps1" @("-InputJson", $file) $ok
    Assert-True ($r.ExitCode -ne 0) "resolve: an entry with an unknown key fails the run"
    Assert-True ($r.Output -match "reply") "resolve: the error names the unknown key"
    Assert-True (@(Get-ApiCalls $r).Count -eq 0) "resolve: no thread is touched when any entry has an unknown key"

    # 2. A missing threadId is refused before anything is sent.
    $file = Write-ActionsFile '[{"threadId":"PRRT_a","body":"fine"},{"body":"orphan"}]'
    $r = Invoke-WithFakeGh "resolve-pr-threads.ps1" @("-InputJson", $file) $ok
    Assert-True ($r.ExitCode -ne 0) "resolve: an entry without threadId fails the run"
    Assert-True (@(Get-ApiCalls $r).Count -eq 0) "resolve: no thread is touched when any entry lacks threadId"

    # 3. Reply text arrives byte-exact, through a BOM-less UTF-8 file.
    $reply = "Fixed in ``abc1234`` " + [char]0x2014 + " see ""C:\code\x\y.cpp"" (na" + [char]0x00EF + "ve " + [char]0x2713 + ")"
    $entries = @(@{ threadId = "PRRT_c"; body = $reply; resolve = $true })
    $file = Write-ActionsFile (ConvertTo-Json -InputObject $entries -Depth 4)
    $r = Invoke-WithFakeGh "resolve-pr-threads.ps1" @("-InputJson", $file) $ok
    $api = @(Get-ApiCalls $r)
    Assert-True ($r.ExitCode -eq 0) "resolve: a valid reply-and-resolve entry exits 0"
    Assert-True ($api.Count -eq 2) "resolve: one reply call and one resolve call (got $($api.Count))"
    if ($api.Count -ge 1) {
        Assert-True (Test-InputIsFile $api[0]) "resolve: the reply payload is passed as a file, not piped on stdin"
        Assert-True (Test-NoBom $api[0].Input) "resolve: the reply payload has no BOM"
        $sent = $null
        try { $sent = ($utf8.GetString($api[0].Input) | ConvertFrom-Json).variables.body } catch { }
        Assert-True ([string]::Equals([string]$sent, $reply, [StringComparison]::Ordinal)) "resolve: the reply body reaches gh byte-exact"
    }

    # 4. No body: resolve only.
    $file = Write-ActionsFile '[{"threadId":"PRRT_d"}]'
    $r = Invoke-WithFakeGh "resolve-pr-threads.ps1" @("-InputJson", $file) $ok
    $api = @(Get-ApiCalls $r)
    Assert-True ($r.ExitCode -eq 0 -and $api.Count -eq 1) "resolve: an entry without body only resolves"
    Assert-True ($r.Output -match "OK resolved PRRT_d") "resolve: reports the thread as resolved"

    # 5. fetch sends its query as a file and prints the thread.
    $fetchResponse = '{"data":{"repository":{"pullRequest":{"reviewThreads":{"nodes":[{"id":"PRRT_e","isResolved":false,"isOutdated":false,"path":"src/x.cpp","line":7,"comments":{"nodes":[{"databaseId":1,"author":{"login":"bot"},"body":"Please check this.","createdAt":"2026-12-08T00:00:00Z"}]}}]}}}}}'
    $r = Invoke-WithFakeGh "fetch-pr-threads.ps1" @("-Pr", "27", "-Owner", "o", "-Repo", "r", "-UnresolvedOnly") $fetchResponse
    $api = @(Get-ApiCalls $r)
    Assert-True ($r.ExitCode -eq 0) "fetch: exits 0"
    Assert-True ($api.Count -eq 1 -and (Test-InputIsFile $api[0])) "fetch: the query is passed as a file, not piped on stdin"
    if ($api.Count -ge 1 -and $null -ne $api[0].Input) {
        $pr = $null
        try { $pr = ($utf8.GetString($api[0].Input) | ConvertFrom-Json).variables.pr } catch { }
        Assert-True ($pr -eq 27) "fetch: the query asks for PR 27"
    }
    Assert-True ($r.Output -match "id=PRRT_e" -and $r.Output -match "Please check this\.") "fetch: prints the unresolved thread and its comment"

    # 6. Non-ASCII comment text survives to the script's own output.
    $fancy = "Caf" + [char]0x00E9 + " " + [char]0x2014 + " na" + [char]0x00EF + "ve " + [char]0x2713
    $fancyResponse = $fetchResponse.Replace("Please check this.", $fancy)
    $r = Invoke-WithFakeGh "fetch-pr-threads.ps1" @("-Pr", "27", "-Owner", "o", "-Repo", "r") $fancyResponse
    Assert-True ($r.ExitCode -eq 0 -and $r.Output.Contains($fancy)) "fetch: non-ASCII comment text is printed intact (UTF-8)"

    # 7. Without -Owner/-Repo outside a git repository: the friendly error, not a native-command exception.
    $noRepo = Join-Path $scratch "not-a-repo"
    New-Item -ItemType Directory -Force -Path $noRepo | Out-Null
    $r = Invoke-WithFakeGh "fetch-pr-threads.ps1" @("-Pr", "27") $fetchResponse $noRepo
    Assert-True ($r.ExitCode -ne 0 -and $r.Output -match "Pass -Owner and -Repo") "fetch: without an origin remote, asks for -Owner and -Repo"

    # 8. Wrongly typed values are refused before anything is sent.
    $file = Write-ActionsFile '[{"threadId":123,"body":"x"}]'
    $r = Invoke-WithFakeGh "resolve-pr-threads.ps1" @("-InputJson", $file) $ok
    Assert-True ($r.ExitCode -ne 0 -and @(Get-ApiCalls $r).Count -eq 0) "resolve: a non-string threadId is refused"
    $file = Write-ActionsFile '[{"threadId":"PRRT_f","body":{"a":1}}]'
    $r = Invoke-WithFakeGh "resolve-pr-threads.ps1" @("-InputJson", $file) $ok
    Assert-True ($r.ExitCode -ne 0 -and @(Get-ApiCalls $r).Count -eq 0) "resolve: a non-string body is refused"

    # 9. Every top-level element reaches validation: a null or nested-array entry rejects the file (PR #28 review).
    foreach ($bad in @('null', '[]', '[1]')) {
        $file = Write-ActionsFile ('[{"threadId":"PRRT_g","body":"ok"},' + $bad + ']')
        $r = Invoke-WithFakeGh "resolve-pr-threads.ps1" @("-InputJson", $file) $ok
        Assert-True ($r.ExitCode -ne 0 -and @(Get-ApiCalls $r).Count -eq 0 -and $r.Output -match "entry 1 is not an object") "resolve: a $bad entry beside a valid one rejects the file"
    }

    # 10. A key that is present must hold a value of its type: explicit nulls are refused, omitted keys are fine.
    foreach ($entry in @('{"threadId":"PRRT_h","resolve":null}', '{"threadId":"PRRT_h","body":null}', '{"threadId":"PRRT_h","body":"x","resolve":null}')) {
        $file = Write-ActionsFile "[$entry]"
        $r = Invoke-WithFakeGh "resolve-pr-threads.ps1" @("-InputJson", $file) $ok
        Assert-True ($r.ExitCode -ne 0 -and @(Get-ApiCalls $r).Count -eq 0) "resolve: $entry is refused"
    }

    # 10b. The file must be a JSON array; empty, whitespace, null, an object or bad JSON is refused (exit 1, 0 calls).
    foreach ($whole in @('', '   ', 'null', '{"threadId":"PRRT_o"}', '[{"threadId":"PRRT_p"', '[[{"threadId":"PRRT_q"}]]')) {
        $file = Write-ActionsFile $whole
        $r = Invoke-WithFakeGh "resolve-pr-threads.ps1" @("-InputJson", $file) $ok
        Assert-True ($r.ExitCode -ne 0 -and @(Get-ApiCalls $r).Count -eq 0 -and $r.Output -match "no thread was touched") "resolve: file '$whole' is refused"
    }

    # 10c. Keys are case-sensitive, and an empty object names the missing threadId, not a blank key.
    $file = Write-ActionsFile '[{"ThreadId":"PRRT_c"}]'
    $r = Invoke-WithFakeGh "resolve-pr-threads.ps1" @("-InputJson", $file) $ok
    Assert-True ($r.ExitCode -ne 0 -and @(Get-ApiCalls $r).Count -eq 0 -and $r.Output -match "unknown key\(s\): ThreadId") "resolve: a 'ThreadId' key is refused"
    $file = Write-ActionsFile '[{}]'
    $r = Invoke-WithFakeGh "resolve-pr-threads.ps1" @("-InputJson", $file) $ok
    Assert-True ($r.ExitCode -ne 0 -and $r.Output -notmatch "unknown key" -and $r.Output -match "no threadId") "resolve: an empty object reports only the missing threadId"

    # 11. A single-entry array and a two-entry array still work.
    $file = Write-ActionsFile '[{"threadId":"PRRT_i"}]'
    $r = Invoke-WithFakeGh "resolve-pr-threads.ps1" @("-InputJson", $file) $ok
    Assert-True ($r.ExitCode -eq 0 -and @(Get-ApiCalls $r).Count -eq 1) "resolve: a one-entry array resolves one thread"
    $file = Write-ActionsFile '[{"threadId":"PRRT_j"},{"threadId":"PRRT_k","body":"y"}]'
    $r = Invoke-WithFakeGh "resolve-pr-threads.ps1" @("-InputJson", $file) $ok
    Assert-True ($r.ExitCode -eq 0 -and @(Get-ApiCalls $r).Count -eq 3) "resolve: a two-entry array makes three calls"
} finally {
    $env:PATH = $savedPath
    Remove-Item Env:FAKE_GH_LOG, Env:FAKE_GH_RESPONSE -ErrorAction SilentlyContinue
    Remove-Item -Recurse -Force $scratch -ErrorAction SilentlyContinue
}

if ($script:failures -gt 0) {
    Write-Host "$($script:failures) check(s) failed." -ForegroundColor Red
    exit 1
}
Write-Host "All github-pr-review checks passed." -ForegroundColor Green
exit 0
