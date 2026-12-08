<#
.SYNOPSIS
    Replies to and/or resolves GitHub PR review threads from a JSON file, so Windows and
    PowerShell quoting never mangles markdown or double quotes.
.DESCRIPTION
    -InputJson is a UTF-8 JSON array of entries with exactly these keys:
        threadId  (required) the review thread id, e.g. "PRRT_..."
        body      (optional) reply text; omit or leave empty to resolve without replying
        resolve   (optional) false to reply without resolving; default true
    The whole file is checked first: an entry without threadId, or with any other key
    (e.g. "reply" instead of "body"), fails the run before any thread is touched.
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

    # Windows PowerShell 5.1 reads BOM-less files as ANSI unless told otherwise, and its
    # ConvertFrom-Json emits a JSON array as one object; the ForEach-Object unrolls it.
    $parsed = Get-Content -Raw -Encoding UTF8 -Path $InputJson | ConvertFrom-Json
    $items = @($parsed | ForEach-Object { $_ })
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
        $unknown = @($item.PSObject.Properties.Name | Where-Object { $allowedKeys -notcontains $_ })
        if ($unknown.Count -gt 0) {
            $problems += "entry $i has unknown key(s): $($unknown -join ', ') (allowed: $($allowedKeys -join ', '); the reply text goes in 'body')"
        }
        if ($null -eq $item.threadId -or $item.threadId -isnot [string] -or [string]::IsNullOrWhiteSpace($item.threadId)) {
            $problems += "entry $i has no threadId string"
        }
        if ($null -ne $item.body -and $item.body -isnot [string]) {
            $problems += "entry $i has a non-string body"
        }
        if ($null -ne $item.resolve -and $item.resolve -isnot [bool]) {
            $problems += "entry $i has a non-boolean resolve value '$($item.resolve)' (use true or false, unquoted)"
        } elseif ($item.resolve -eq $false -and [string]::IsNullOrWhiteSpace([string]$item.body)) {
            $problems += "entry $i has no body and resolve false, so it would do nothing"
        }
    }
    if ($problems.Count -gt 0) {
        Write-Output "[github-pr-review] $InputJson rejected; no thread was touched:"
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
