<#
.SYNOPSIS
    Registers a source or header file in vs/dosbox-x.vcxproj and vs/dosbox-x.vcxproj.filters.
.DESCRIPTION
    Inserts <ClCompile> or <ClInclude> items, and any missing filter declarations, as new
    lines only. Every existing byte of both project files is kept: the files mix CRLF and
    LF line endings, and an XML load/save round trip would rewrite the whole file (and add
    a BOM). Each inserted line copies the indentation and line ending of the item it is
    inserted after.
    Guarantees:
    1. Insert-only edits; the result is re-parsed as XML before it is written.
    2. Kiosk, imgui and sqlite3 .c/.cpp units get the non-SDL2 exclusion guard
       (<ExcludedFromBuild Condition="!$(Configuration.Contains('SDL2'))">true</ExcludedFromBuild>).
    3. The filter follows the folder: src\kiosk\ingest\archive\x.cpp goes under
       Sources\kiosk\ingest\archive, and missing filter declarations are added.
    4. Running it again for a registered file changes nothing.
    Test: .agents/skills/msbuild-runner/tests/add-source.Tests.ps1 (run under powershell.exe and pwsh).
#>

[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)]
    [string]$FilePath,

    [string]$Filter = "",
    [switch]$KioskOnly = $true,
    [string]$VcxprojPath = "vs/dosbox-x.vcxproj",
    [string]$FiltersPath = "vs/dosbox-x.vcxproj.filters"
)

$ErrorActionPreference = "Stop"
$utf8NoBom = New-Object System.Text.UTF8Encoding($false)

# --- Byte-preserving text helpers ---------------------------------------------------

# Reads a file as UTF-8 and remembers whether it started with a BOM.
function Read-ProjectFile([string]$Path) {
    $bytes = [IO.File]::ReadAllBytes($Path)
    $hasBom = ($bytes.Length -ge 3 -and $bytes[0] -eq 0xEF -and $bytes[1] -eq 0xBB -and $bytes[2] -eq 0xBF)
    $offset = if ($hasBom) { 3 } else { 0 }
    $text = $utf8NoBom.GetString($bytes, $offset, $bytes.Length - $offset)
    # Lines keep their own terminators, so CRLF and LF lines survive untouched.
    $lines = New-Object System.Collections.Generic.List[string]
    foreach ($l in [regex]::Split($text, '(?<=\n)')) { if ($l -ne "") { $lines.Add($l) } }
    return [pscustomobject]@{ Path = $Path; HasBom = $hasBom; Lines = $lines }
}

function Get-LineEol([string]$Line) {
    if ($Line.EndsWith("`r`n")) { return "`r`n" }
    if ($Line.EndsWith("`n")) { return "`n" }
    return "`r`n"
}

function Get-LineIndent([string]$Line) {
    return ([regex]::Match($Line, '^[ \t]*')).Value
}

# Fails the run, before anything is written, if the edited text would not parse as XML.
function Assert-ProjectFileParses($File) {
    try {
        [void][xml]([string]::Concat($File.Lines.ToArray()))
    } catch {
        Write-Error "[add-source] Refusing to write $($File.Path): the edited file would not parse as XML. $_"
        exit 1
    }
}

# Writes the edited text back with the original BOM state.
function Write-ProjectFile($File) {
    $text = [string]::Concat($File.Lines.ToArray())
    $body = $utf8NoBom.GetBytes($text)
    if ($File.HasBom) {
        $bytes = New-Object byte[] ($body.Length + 3)
        $bytes[0] = 0xEF; $bytes[1] = 0xBB; $bytes[2] = 0xBF
        [Array]::Copy($body, 0, $bytes, 3, $body.Length)
    } else {
        $bytes = $body
    }
    [IO.File]::WriteAllBytes($File.Path, $bytes)
}

# Index of the single line that opens <Tag Include="Value"...; fails on zero or several.
# The attribute is XML-decoded and compared exactly, as [xml] reported it.
function Find-ItemStartLine($File, [string]$Tag, [string]$Include) {
    $pattern = '^\s*<' + $Tag + '\s+Include="([^"]*)"'
    $found = @()
    for ($i = 0; $i -lt $File.Lines.Count; $i++) {
        $m = [regex]::Match($File.Lines[$i], $pattern)
        if ($m.Success -and [string]::Equals([System.Net.WebUtility]::HtmlDecode($m.Groups[1].Value), $Include, [StringComparison]::Ordinal)) {
            $found += $i
        }
    }
    if ($found.Count -ne 1) {
        Write-Error "[add-source] Expected one <$Tag Include=`"$Include`"> line in $($File.Path), found $($found.Count)."
        exit 1
    }
    return $found[0]
}

# Index of the line that closes the element opened at $Start (the start line itself when
# it is self-closing).
function Find-ItemEndLine($File, [int]$Start, [string]$Tag) {
    if ($File.Lines[$Start] -match '/>\s*$') { return $Start }
    for ($i = $Start + 1; $i -lt $File.Lines.Count; $i++) {
        if ($File.Lines[$i] -match ('^\s*</' + $Tag + '>\s*$')) { return $i }
    }
    Write-Error "[add-source] No closing </$Tag> after line $($Start + 1) of $($File.Path)."
    exit 1
}

# Inserts $Body (lines without terminators) after the element opened at $AnchorStart,
# indented like the anchor (children two spaces deeper) and ending like the anchor's last line.
function Add-LinesAfter($File, [int]$AnchorStart, [string]$Tag, [object[]]$Body) {
    $end = Find-ItemEndLine $File $AnchorStart $Tag
    $indent = Get-LineIndent $File.Lines[$AnchorStart]
    $eol = Get-LineEol $File.Lines[$end]
    $at = $end + 1
    foreach ($entry in $Body) {
        $depth = [int]$entry[0]
        $File.Lines.Insert($at, $indent + ("  " * $depth) + [string]$entry[1] + $eol)
        $at++
    }
}

function ConvertTo-XmlAttr([string]$Value) {
    return [System.Security.SecurityElement]::Escape($Value)
}

# Picks the item to insert after: the last item of the same kind under the same top-level
# folder (e.g. ..\src\kiosk\), otherwise the last item of that kind in the file.
function Select-AnchorInclude([System.Xml.XmlNodeList]$Nodes, [string]$NewPath) {
    if ($Nodes.Count -eq 0) { return $null }
    $prefix = ""
    $m = [regex]::Match($NewPath, '^((?:\.\.\\)*[^\\]+\\[^\\]+\\)')
    if ($m.Success) { $prefix = $m.Groups[1].Value }
    $anchor = $null
    foreach ($n in $Nodes) {
        if ($prefix -and $n.GetAttribute("Include").StartsWith($prefix, [StringComparison]::OrdinalIgnoreCase)) {
            $anchor = $n.GetAttribute("Include")
        }
    }
    if (-not $anchor) { $anchor = $Nodes[$Nodes.Count - 1].GetAttribute("Include") }
    return $anchor
}

# --- Resolve inputs -------------------------------------------------------------------

if (-not (Test-Path $VcxprojPath)) {
    Write-Error "[add-source] Project file not found: $VcxprojPath"
    exit 1
}

$projFullPath = (Resolve-Path $VcxprojPath).Path
$projDir = Split-Path -Parent $projFullPath

$resolvedSrcFile = ""
if (Test-Path $FilePath) {
    $resolvedSrcFile = (Resolve-Path $FilePath).Path
} else {
    $candInProj = Join-Path $projDir $FilePath
    if (Test-Path $candInProj) {
        $resolvedSrcFile = (Resolve-Path $candInProj).Path
    } else {
        Write-Error "[add-source] Source file not found: '$FilePath'. Please provide a valid file path."
        exit 1
    }
}

if (-not (Test-Path $resolvedSrcFile -PathType Leaf)) {
    Write-Error "[add-source] Target path is not a file: '$resolvedSrcFile'"
    exit 1
}

# Relative path from vs/ to the source file, with backslashes.
$uriProj = [System.Uri]($projDir.TrimEnd('\', '/') + [System.IO.Path]::DirectorySeparatorChar)
$uriFile = [System.Uri]$resolvedSrcFile
$relUri = $uriProj.MakeRelativeUri($uriFile)
$normalizedPath = [System.Uri]::UnescapeDataString($relUri.ToString()).Replace('/', '\')

$ext = [System.IO.Path]::GetExtension($resolvedSrcFile).ToLower()
$isSource = $ext -in @(".cpp", ".c")
$isHeader = $ext -in @(".h", ".hpp")

if (-not $isSource -and -not $isHeader) {
    Write-Error "[add-source] Unsupported file extension '$ext'. Expected .cpp, .c, .h, or .hpp."
    exit 1
}

# The filter follows the folder for kiosk files; libs keep their library-level filter.
if (-not $Filter) {
    $kioskDir = [regex]::Match($normalizedPath, '(?i)^(?:\.\.\\)*src\\(kiosk(?:\\[^\\]+)*)\\[^\\]+$')
    if ($kioskDir.Success) {
        $Filter = "Sources\" + $kioskDir.Groups[1].Value
    } elseif ($normalizedPath -match '(?i)src\\libs\\imgui') {
        $Filter = "Sources\libs\imgui"
    } elseif ($normalizedPath -match '(?i)src\\libs\\sqlite3') {
        $Filter = "Sources\libs\sqlite3"
    } else {
        $Filter = "Sources"
    }
}
$Filter = ($Filter.Replace('/', '\') -replace '\\{2,}', '\').Trim('\')
if (-not $Filter) {
    Write-Error "[add-source] -Filter is empty after normalisation."
    exit 1
}

$tag = if ($isSource) { "ClCompile" } else { "ClInclude" }
$includeAttr = ConvertTo-XmlAttr $normalizedPath

# --- vs/dosbox-x.vcxproj ----------------------------------------------------------------

# Both files are edited in memory first and written only once both edits are known to be
# good, so a failure leaves both untouched.
$projChanged = $false
$filt = $null
$filtChanged = $false
$declaredNow = @()
$filtItemAdded = $false

$proj = Read-ProjectFile $projFullPath
$projXml = [xml]([string]::Concat($proj.Lines.ToArray()))
$nsMgr = [System.Xml.XmlNamespaceManager]::new($projXml.NameTable)
$nsMgr.AddNamespace("ms", $projXml.DocumentElement.NamespaceURI)

$projNodes = $projXml.SelectNodes("//ms:$tag", $nsMgr)
$alreadyInProj = $false
foreach ($node in $projNodes) {
    if ($node.GetAttribute("Include") -eq $normalizedPath) { $alreadyInProj = $true; break }
}

if ($alreadyInProj) {
    Write-Host "[add-source] Already present in ${VcxprojPath}: $normalizedPath" -ForegroundColor Yellow
} else {
    $anchor = Select-AnchorInclude $projNodes $normalizedPath
    if (-not $anchor) {
        Write-Error "[add-source] No existing <$tag> item in $VcxprojPath to insert after."
        exit 1
    }

    $isKioskOrImgui = ($normalizedPath -match '(?i)[\\/]kiosk([\\/]|$)' -or $normalizedPath -match '(?i)[\\/]imgui([\\/]|$)' -or $normalizedPath -match '(?i)[\\/]sqlite3([\\/]|$)')
    $shouldApplyExclusion = $isSource -and ($isKioskOrImgui -or ($PSBoundParameters.ContainsKey('KioskOnly') -and $KioskOnly))

    if ($shouldApplyExclusion) {
        $body = @(
            , @(0, "<$tag Include=`"$includeAttr`">")
            , @(1, "<ExcludedFromBuild Condition=`"!`$(Configuration.Contains('SDL2'))`">true</ExcludedFromBuild>")
            , @(0, "</$tag>")
        )
    } else {
        $body = @(, @(0, "<$tag Include=`"$includeAttr`" />"))
    }

    $start = Find-ItemStartLine $proj $tag $anchor
    Add-LinesAfter $proj $start $tag $body
    $projChanged = $true
}

# --- vs/dosbox-x.vcxproj.filters --------------------------------------------------------

if (Test-Path $FiltersPath) {
    $filtersFullPath = (Resolve-Path $FiltersPath).Path
    $filt = Read-ProjectFile $filtersFullPath
    $filtXml = [xml]([string]::Concat($filt.Lines.ToArray()))
    $nsFilters = [System.Xml.XmlNamespaceManager]::new($filtXml.NameTable)
    $nsFilters.AddNamespace("ms", $filtXml.DocumentElement.NamespaceURI)

    # Declare the filter and any missing parents, after the last existing declaration.
    $declNodes = $filtXml.SelectNodes("//ms:ItemGroup/ms:Filter[@Include]", $nsFilters)
    $declared = @{}
    foreach ($d in $declNodes) { $declared[$d.GetAttribute("Include").ToLowerInvariant()] = $true }
    if ($declNodes.Count -gt 0) {
        $lastDecl = $declNodes[$declNodes.Count - 1].GetAttribute("Include")
        $acc = ""
        foreach ($part in $Filter.Split('\')) {
            $acc = if ($acc) { $acc + "\" + $part } else { $part }
            if ($declared.ContainsKey($acc.ToLowerInvariant())) { continue }
            $guid = "{" + [System.Guid]::NewGuid().ToString() + "}"
            $start = Find-ItemStartLine $filt "Filter" $lastDecl
            Add-LinesAfter $filt $start "Filter" @(
                , @(0, "<Filter Include=`"$(ConvertTo-XmlAttr $acc)`">")
                , @(1, "<UniqueIdentifier>$guid</UniqueIdentifier>")
                , @(0, "</Filter>")
            )
            $declared[$acc.ToLowerInvariant()] = $true
            $lastDecl = $acc
            $filtChanged = $true
            $declaredNow += $acc
        }
    }

    $filtNodes = $filtXml.SelectNodes("//ms:$tag", $nsFilters)
    $alreadyInFilters = $false
    foreach ($fNode in $filtNodes) {
        if ($fNode.GetAttribute("Include") -eq $normalizedPath) { $alreadyInFilters = $true; break }
    }

    if ($alreadyInFilters) {
        Write-Host "[add-source] Already present in ${FiltersPath}: $normalizedPath" -ForegroundColor Yellow
    } else {
        $anchor = Select-AnchorInclude $filtNodes $normalizedPath
        if (-not $anchor) {
            Write-Error "[add-source] No existing <$tag> item in $FiltersPath to insert after."
            exit 1
        }
        $start = Find-ItemStartLine $filt $tag $anchor
        Add-LinesAfter $filt $start $tag @(
            , @(0, "<$tag Include=`"$includeAttr`">")
            , @(1, "<Filter>$(ConvertTo-XmlAttr $Filter)</Filter>")
            , @(0, "</$tag>")
        )
        $filtChanged = $true
        $filtItemAdded = $true
    }

}

# --- Write both files, or neither -------------------------------------------------------

if ($projChanged) { Assert-ProjectFileParses $proj }
if ($filtChanged) { Assert-ProjectFileParses $filt }
if ($projChanged) {
    Write-ProjectFile $proj
    Write-Host "[add-source] Successfully added '$normalizedPath' to $VcxprojPath" -ForegroundColor Green
}
if ($filtChanged) {
    Write-ProjectFile $filt
    foreach ($d in $declaredNow) { Write-Host "[add-source] Declared missing filter: '$d'" -ForegroundColor Cyan }
    if ($filtItemAdded) {
        Write-Host "[add-source] Successfully added '$normalizedPath' (Filter: '$Filter') to $FiltersPath" -ForegroundColor Green
    }
}
