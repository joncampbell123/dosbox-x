<#
.SYNOPSIS
    Replies to and/or resolves GitHub PR review threads from a JSON file, so Windows and
    PowerShell quoting never mangles markdown or double quotes.
.DESCRIPTION
    -InputJson is a UTF-8 JSON array of entries with exactly these keys:
        threadId  (required) the review thread id, e.g. "PRRT_..."
        body      (optional) reply text string; omit the key to resolve without replying
        resolve   (optional) boolean; false to reply without resolving; default true
    The whole file is checked first: an element that is not an object, an entry without
    threadId, with any other key (e.g. "reply" instead of "body"), or with a present key of
    the wrong type (null included), fails the run before any thread is touched.
    Works under Windows PowerShell 5.1 and PowerShell 7 (see gh-graphql.ps1).
#>
param(
    [Parameter(Mandatory = $true)]
    [string]$InputJson
)

$ErrorActionPreference = "Stop"
. "$PSScriptRoot/gh-graphql.ps1"

Enter-Utf8Output
try {
    if (-not (Test-Path $InputJson)) {
        Write-Error "[github-pr-review] Input JSON file not found: $InputJson"
        exit 1
    }

    # Windows PowerShell 5.1 reads BOM-less files as ANSI unless told otherwise. Parse without
    # enumerating (5.1 never enumerates; pwsh needs -NoEnumerate) so every top-level element,
    # including null or a nested array, stays one entry and reaches validation. Plain
    # statements only: assigning an if-expression unrolls an array, and 5.1 then turns a
    # one-entry file into a bare object without .Count, which would skip validation.
    $rejected = "[github-pr-review] $InputJson rejected; no thread was touched:"
    $raw = Get-Content -Raw -Encoding UTF8 -Path $InputJson
    if ([string]::IsNullOrWhiteSpace($raw)) {
        Write-Output "$rejected`n  - the file is empty; expected a JSON array of entries"
        exit 1
    }
    $jsonArgs = @{ InputObject = $raw }
    $cfj = Get-Command ConvertFrom-Json
    if ($cfj.Parameters.ContainsKey("NoEnumerate")) { $jsonArgs.NoEnumerate = $true }
    # pwsh 7.5+ would otherwise turn a body that looks like an ISO date into a [datetime].
    if ($cfj.Parameters.ContainsKey("DateKind")) { $jsonArgs.DateKind = "String" }
    try {
        # pwsh's ConvertFrom-Json silently completes truncated input (a half-written file
        # would run), so check the syntax strictly first. 5.1's parser is already strict.
        if ($null -ne ("System.Text.Json.JsonDocument" -as [type])) {
            ([System.Text.Json.JsonDocument]::Parse($raw)).Dispose()
        }
        $parsed = ConvertFrom-Json @jsonArgs
    } catch {
        Write-Output "$rejected`n  - not valid JSON: $($_.Exception.Message)"
        exit 1
    }
    if ($parsed -isnot [array]) {
        Write-Output "$rejected`n  - the top level must be a JSON array of entries"
        exit 1
    }
    [object[]]$items = [object[]]$parsed
    if ($items.Count -eq 0) {
        Write-Output "[github-pr-review] No items in $InputJson."
        exit 0
    }

    # Validate every entry before touching any thread.
    $allowedKeys = @("threadId", "body", "resolve")
    $problems = @()
    for ($i = 0; $i -lt $items.Count; $i++) {
        $item = $items[$i]
        if ($null -eq $item -or $item -isnot [System.Management.Automation.PSCustomObject]) {
            $problems += "entry $i is not an object"
            continue
        }
        # Keys are case-sensitive, as written in the docs ("ThreadId" is an unknown key).
        $keys = @($item.PSObject.Properties | ForEach-Object { $_.Name })
        $unknown = @($keys | Where-Object { $allowedKeys -cnotcontains $_ })
        if ($unknown.Count -gt 0) {
            $problems += "entry $i has unknown key(s): $($unknown -join ', ') (allowed: $($allowedKeys -join ', '); the reply text goes in 'body')"
        }
        if ($null -eq $item.threadId -or $item.threadId -isnot [string] -or [string]::IsNullOrWhiteSpace($item.threadId)) {
            $problems += "entry $i has no threadId string"
        }
        # An omitted key takes its default; a present key must hold its type (null included).
        if ($keys -ccontains "body" -and $item.body -isnot [string]) {
            $problems += "entry $i has a non-string body (omit the key to resolve without replying)"
        }
        if ($keys -ccontains "resolve" -and $item.resolve -isnot [bool]) {
            $problems += "entry $i has a non-boolean resolve value '$($item.resolve)' (use true or false, unquoted)"
        } elseif ($item.resolve -eq $false -and [string]::IsNullOrWhiteSpace([string]$item.body)) {
            $problems += "entry $i has no body and resolve false, so it would do nothing"
        }
    }
    if ($problems.Count -gt 0) {
        Write-Output $rejected
        $problems | ForEach-Object { Write-Output "  - $_" }
        exit 1
    }

    Assert-GhAuth

    $replyQuery = 'mutation($threadId: ID!, $body: String!) { addPullRequestReviewThreadReply(input: { pullRequestReviewThreadId: $threadId, body: $body }) { comment { id } } }'
    $resolveQuery = 'mutation($threadId: ID!) { resolveReviewThread(input: { threadId: $threadId }) { thread { id isResolved } } }'

    $failures = 0
    foreach ($item in $items) {
        $id = [string]$item.threadId
        $hasBody = ($null -ne $item.body) -and (-not [string]::IsNullOrWhiteSpace([string]$item.body))
        $doResolve = if ($null -eq $item.resolve) { $true } else { [bool]$item.resolve }

        if ($hasBody) {
            $res = Invoke-GhGraphql $replyQuery @{ threadId = $id; body = [string]$item.body }
            if ($res.ExitCode -ne 0) {
                Write-Output "FAIL reply   $id : $($res.Message)"
                $failures++
                continue
            }
        }

        if ($doResolve) {
            $res = Invoke-GhGraphql $resolveQuery @{ threadId = $id }
            if ($res.ExitCode -ne 0) {
                Write-Output "FAIL resolve $id : $($res.Message)"
                $failures++
                continue
            }
        }

        $action = if ($hasBody -and $doResolve) { "replied & resolved" } elseif ($hasBody) { "replied" } else { "resolved" }
        Write-Output "OK $action $id"
    }

    if ($failures -gt 0) {
        exit 1
    }
    exit 0
} finally {
    Exit-Utf8Output
}
