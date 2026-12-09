<#
.SYNOPSIS
    Shared gh helpers for the github-pr-review scripts. Dot-source it:  . "$PSScriptRoot/gh-graphql.ps1"
.DESCRIPTION
    The GraphQL payload goes to gh as a file (`gh api graphql --input <file>`), never piped
    on stdin: Windows PowerShell 5.1 pipes text to native programs in a way gh cannot parse
    ("Problems parsing JSON (HTTP 400)"), and it would also squash non-ASCII to "?" through
    its ASCII $OutputEncoding. The file is BOM-less UTF-8. Between Enter-Utf8Output and
    Exit-Utf8Output, gh's output is decoded, and the script's output written, as UTF-8.
    Works the same under PowerShell 7 (pwsh).
#>

$script:GhUtf8NoBom = New-Object System.Text.UTF8Encoding($false)
$script:GhSavedOutputEncoding = $null

# Switches the console output encoding to UTF-8 for the rest of the script: gh's output is
# then decoded as UTF-8, and the script's own output (review comments with dashes, quotes,
# emoji) reaches whoever reads it intact. The console is shared with the caller, so pair it
# with Exit-Utf8Output in a finally block.
function Enter-Utf8Output {
    try {
        $script:GhSavedOutputEncoding = [Console]::OutputEncoding
        [Console]::OutputEncoding = $script:GhUtf8NoBom
    } catch {
        $script:GhSavedOutputEncoding = $null
    }
}

function Exit-Utf8Output {
    if ($null -ne $script:GhSavedOutputEncoding) {
        try { [Console]::OutputEncoding = $script:GhSavedOutputEncoding } catch { }
        $script:GhSavedOutputEncoding = $null
    }
}

# Runs a native program. Returns @{ ExitCode; Output (stdout); Message (stderr then stdout,
# for error reports) }. Native stderr never becomes a terminating error, whatever the
# caller's $ErrorActionPreference (Windows PowerShell 5.1 turns it into one under "Stop").
function Invoke-NativeCommand([string]$Exe, [string[]]$NativeArgs) {
    $prevEap = $ErrorActionPreference
    try {
        $ErrorActionPreference = "Continue"
        $out = & $Exe @NativeArgs 2>&1
        $code = $LASTEXITCODE
    } catch {
        $out = @("$_")
        $code = 1
    } finally {
        $ErrorActionPreference = $prevEap
    }
    # Keep stdout (the JSON) apart from stderr (gh's messages), so a warning on stderr
    # cannot break ConvertFrom-Json.
    $stdout = @($out | Where-Object { $_ -isnot [System.Management.Automation.ErrorRecord] } | ForEach-Object { "$_" }) -join "`n"
    $stderr = @($out | Where-Object { $_ -is [System.Management.Automation.ErrorRecord] } | ForEach-Object { "$_" }) -join "`n"
    $message = (@($stderr, $stdout) | Where-Object { $_ }) -join "`n"
    return [pscustomobject]@{ ExitCode = $code; Output = $stdout; Message = $message }
}

function Invoke-GhCommand([string[]]$GhArgs) {
    return Invoke-NativeCommand "gh" $GhArgs
}

# Fails the calling script when gh is not authenticated.
function Assert-GhAuth {
    $auth = Invoke-GhCommand @("auth", "status")
    if ($auth.ExitCode -ne 0) {
        Write-Error "[github-pr-review] gh auth check failed. If GITHUB_TOKEN is set to a stale token, clear it or run 'gh auth login'.`n$($auth.Message)"
        exit 1
    }
}

# Sends one GraphQL request ($Query plus a hashtable of $Variables). Returns what
# Invoke-GhCommand returns.
function Invoke-GhGraphql([string]$Query, [hashtable]$Variables) {
    $payload = @{ query = $Query; variables = $Variables } | ConvertTo-Json -Depth 6 -Compress
    $tmp = Join-Path ([IO.Path]::GetTempPath()) ("gh-graphql-" + [guid]::NewGuid().ToString("N") + ".json")
    try {
        [IO.File]::WriteAllText($tmp, $payload, $script:GhUtf8NoBom)
        return Invoke-GhCommand @("api", "graphql", "--input", $tmp)
    } finally {
        Remove-Item -LiteralPath $tmp -Force -ErrorAction SilentlyContinue
    }
}
