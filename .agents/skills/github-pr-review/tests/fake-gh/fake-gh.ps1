<#
.SYNOPSIS
    Test double for the GitHub CLI, used by github-pr-review.Tests.ps1 through gh.cmd.
.DESCRIPTION
    Every call is logged to $env:FAKE_GH_LOG as call-N.args (one argument per line).
    - "gh auth status" exits 0.
    - "gh api graphql --input <src>" stores the exact request bytes as call-N.input,
      reading them from the file <src>, or from stdin when <src> is "-". It then writes
      the bytes of $env:FAKE_GH_RESPONSE to stdout and exits 0.
    Anything else exits 1.
#>
$ErrorActionPreference = "Stop"

# gh.cmd passes its raw command line in FAKE_GH_ARGS; split it into arguments,
# honouring double quotes.
$argv = @([regex]::Matches([string]$env:FAKE_GH_ARGS, '"([^"]*)"|(\S+)') | ForEach-Object {
        if ($_.Groups[1].Success) { $_.Groups[1].Value } else { $_.Groups[2].Value }
    })

$log = $env:FAKE_GH_LOG
$n = @(Get-ChildItem -Path $log -Filter "call-*.args").Count + 1
[IO.File]::WriteAllLines((Join-Path $log "call-$n.args"), [string[]]$argv)

if ($argv.Count -ge 2 -and $argv[0] -eq "auth" -and $argv[1] -eq "status") {
    exit 0
}

if ($argv.Count -ge 2 -and $argv[0] -eq "api" -and $argv[1] -eq "graphql") {
    $i = [Array]::IndexOf([string[]]$argv, "--input")
    if ($i -lt 0 -or $i + 1 -ge $argv.Count) { exit 1 }
    $src = $argv[$i + 1]
    if ($src -eq "-") {
        $ms = New-Object IO.MemoryStream
        [Console]::OpenStandardInput().CopyTo($ms)
        $bytes = $ms.ToArray()
    } else {
        $bytes = [IO.File]::ReadAllBytes($src)
    }
    [IO.File]::WriteAllBytes((Join-Path $log "call-$n.input"), $bytes)

    $resp = [IO.File]::ReadAllBytes($env:FAKE_GH_RESPONSE)
    $out = [Console]::OpenStandardOutput()
    $out.Write($resp, 0, $resp.Length)
    $out.Flush()
    exit 0
}

exit 1
