<#
.SYNOPSIS
    Fetches GitHub PR review threads cleanly via gh api graphql with compact output.
#>
param(
    [Parameter(Mandatory = $true)]
    [int]$Pr,

    [string]$Owner = "",
    [string]$Repo = "",
    [switch]$UnresolvedOnly,
    [int]$MaxBodyLines = 12
)

$ErrorActionPreference = "Stop"
. "$PSScriptRoot/gh-graphql.ps1"

Enter-Utf8Output
try {
    # 1. Auth preflight check
    Assert-GhAuth

    # 2. Resolve Owner/Repo if omitted
    if ([string]::IsNullOrWhiteSpace($Owner) -or [string]::IsNullOrWhiteSpace($Repo)) {
        $remote = Invoke-NativeCommand "git" @("remote", "get-url", "origin")
        $remoteUrl = if ($remote.ExitCode -eq 0) { $remote.Output.Trim() } else { "" }
        if ($remoteUrl -match 'github\.com[:/]([^/]+)/([^/.]+?)(?:\.git)?$') {
            if ([string]::IsNullOrWhiteSpace($Owner)) { $Owner = $Matches[1] }
            if ([string]::IsNullOrWhiteSpace($Repo))  { $Repo  = $Matches[2] }
        } else {
            [Console]::Error.WriteLine("[github-pr-review] Could not infer GitHub owner/repo from origin remote. Pass -Owner and -Repo explicitly.")
            exit 1
        }
    }

    $query = @'
query($owner: String!, $repo: String!, $pr: Int!) {
  repository(owner: $owner, name: $repo) {
    pullRequest(number: $pr) {
      reviewThreads(first: 100) {
        nodes {
          id
          isResolved
          isOutdated
          path
          line
          comments(first: 20) {
            nodes {
              databaseId
              author { login }
              body
              createdAt
            }
          }
        }
      }
    }
  }
}
'@

    $res = Invoke-GhGraphql $query @{ owner = $Owner; repo = $Repo; pr = $Pr }
    if ($res.ExitCode -ne 0) {
        Write-Error "[github-pr-review] GraphQL query failed:`n$($res.Message)"
        exit 1
    }

    $data = $res.Output | ConvertFrom-Json
    $threads = @($data.data.repository.pullRequest.reviewThreads.nodes)
    $resolvedCount = @($threads | Where-Object { $_.isResolved }).Count
    $unresolvedCount = $threads.Count - $resolvedCount

    Write-Output "PR #$Pr ($Owner/$Repo) | Total: $($threads.Count) | Resolved: $resolvedCount | Unresolved: $unresolvedCount"
    Write-Output ("=" * 72)

    $filtered = if ($UnresolvedOnly) { @($threads | Where-Object { -not $_.isResolved }) } else { $threads }
    if ($filtered.Count -eq 0) {
        Write-Output "No matching review threads."
        exit 0
    }

    function Clean-ReviewBody([string]$text, [int]$maxLines) {
        if ([string]::IsNullOrEmpty($text)) { return "" }
        # Strip HTML comments, <picture>...</picture> badges, and CodeRabbit AI-agent prompt blocks
        $cleaned = [regex]::Replace($text, '(?s)<!--\s*ai-agent-prompt:start\s*-->.*', '')
        $cleaned = [regex]::Replace($cleaned, '(?s)<!--.*?-->', '')
        $cleaned = [regex]::Replace($cleaned, '(?s)<picture>.*?</picture>', '')
        $cleaned = [regex]::Replace($cleaned, '(?s)<details>.*?</details>', '')
        $cleaned = [regex]::Replace($cleaned, '<[^>]+>', '')
        $lines = @($cleaned -split "`r?`n" | ForEach-Object { $_.TrimEnd() } | Where-Object { $_.Trim() -ne "" })
        if ($lines.Count -gt $maxLines) {
            $lines = @($lines | Select-Object -First $maxLines) + @("... (truncated)")
        }
        return ($lines -join "`n")
    }

    $idx = 0
    foreach ($t in $filtered) {
        $idx++
        $loc = if ($t.line) { "$($t.path):$($t.line)" } else { "$($t.path)" }
        Write-Output "[$idx] id=$($t.id) | resolved=$($t.isResolved) | outdated=$($t.isOutdated) | $loc"
        foreach ($c in $t.comments.nodes) {
            $author = if ($c.author) { $c.author.login } else { "ghost" }
            $body = Clean-ReviewBody $c.body $MaxBodyLines
            Write-Output "  @$author ($($c.createdAt)):"
            foreach ($bl in ($body -split "`n")) {
                Write-Output "    $bl"
            }
        }
        Write-Output ("-" * 72)
    }
} finally {
    Exit-Utf8Output
}
