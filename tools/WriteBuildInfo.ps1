<#
.SYNOPSIS
    Writes LogViewer.version.json, the version marker of a deployed build.

.DESCRIPTION
    Runs in the post-build step of a Release build, before the executable is
    deployed. The marker describes the executable next to it:

      * version     - "major.minor.patch.count", VER_VERSION_STR of Version.h,
      * branch, commit, dirty - the git state of the build (Version.h),
      * linkTime    - TimeDateStamp of the PE header, seconds since 1970 (UTC);
                      a larger one is a newer build (the same scheme as the
                      update check of ClipWatch),
      * built       - linkTime as ISO 8601, for humans,
      * file, size, sha256 - name, size and SHA-256 of the executable; an
                      update copies or downloads it and checks the hash.

    The link time tells builds apart that the version does not: two builds of
    the same commit, or a dirty build after a clean one.

    Deploy the executable first and the marker after it, so a marker never
    announces an executable that is not there yet.

.PARAMETER ExePath
    The built LogViewer.exe.

.PARAMETER VersionHeader
    The Version.h that GenerateVersion.ps1 wrote for this build.

.PARAMETER OutputPath
    Path of the marker; by default LogViewer.version.json next to the executable.

.NOTES
    Written for Windows PowerShell 5.1 as well as PowerShell 7.
#>

[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)]
    [string] $ExePath,

    [Parameter(Mandatory = $true)]
    [string] $VersionHeader,

    [string] $OutputPath = ''
)

Set-StrictMode -Version 2.0
$ErrorActionPreference = 'Stop'

function Write-BuildWarning
{
    param([string] $Message)

    # MSBuild's message format, so the warning shows up in the Error List.
    Write-Host ('WriteBuildInfo.ps1 : warning VER003 : {0}' -f $Message)
}

<#
.SYNOPSIS
    TimeDateStamp of the PE header of a file, or 0.
#>
function Get-LinkTime
{
    param([string] $Path)

    $stream = [System.IO.File]::Open($Path, 'Open', 'Read', 'ReadWrite')
    try
    {
        $reader = New-Object System.IO.BinaryReader($stream)
        $stream.Position = 0x3C
        $peOffset = $reader.ReadInt32()
        $stream.Position = $peOffset
        if ($reader.ReadUInt32() -ne 0x00004550)   # "PE\0\0"
        {
            return 0
        }
        # IMAGE_FILE_HEADER: Machine (2), NumberOfSections (2), TimeDateStamp (4).
        $stream.Position = $peOffset + 8
        return [uint32] $reader.ReadUInt32()
    }
    finally
    {
        $stream.Dispose()
    }
}

<#
.SYNOPSIS
    The value of a "#define NAME value" line of Version.h, without quotes.
#>
function Get-Define
{
    param(
        [string[]] $Lines,
        [string] $Name,
        [string] $Default
    )

    foreach ($line in $Lines)
    {
        if ($line -match ('^\s*#define\s+{0}\s+(.+?)\s*$' -f [regex]::Escape($Name)))
        {
            return ($Matches[1] -replace '^"(.*)"$', '$1')
        }
    }
    return $Default
}

if ([string]::IsNullOrWhiteSpace($OutputPath))
{
    $OutputPath = Join-Path (Split-Path -Parent $ExePath) 'LogViewer.version.json'
}

$header = @()
if (Test-Path -LiteralPath $VersionHeader)
{
    $header = Get-Content -LiteralPath $VersionHeader
}
else
{
    Write-BuildWarning ("'{0}' not found, the marker has no version." -f $VersionHeader)
}

$linkTime = Get-LinkTime -Path $ExePath
if ($linkTime -eq 0)
{
    Write-BuildWarning ("'{0}' has no PE header, the marker has no link time." -f $ExePath)
}

$item = Get-Item -LiteralPath $ExePath
$hash = (Get-FileHash -LiteralPath $ExePath -Algorithm SHA256).Hash.ToLowerInvariant()
$built = ([DateTime]'1970-01-01T00:00:00Z').ToUniversalTime().AddSeconds($linkTime).ToString('yyyy-MM-ddTHH:mm:ssZ')

$info = [ordered] @{
    version  = Get-Define $header 'VER_VERSION_STR' '0.0.0.0'
    branch   = Get-Define $header 'VER_BRANCH' 'unknown'
    commit   = Get-Define $header 'VER_COMMIT_SHORT' 'unknown'
    dirty    = ((Get-Define $header 'VER_DIRTY' '0') -eq '1')
    linkTime = $linkTime
    built    = $built
    file     = $item.Name
    size     = $item.Length
    sha256   = $hash
}

# ASCII, no byte order mark: every value is ASCII anyway.
$json = $info | ConvertTo-Json
Set-Content -LiteralPath $OutputPath -Value $json -Encoding ASCII

Write-Host ('Build info {0} ({1}: {2}), linked {3}, written to {4}.' -f `
    $info.version, $info.branch, $info.commit, $built, $OutputPath)
exit 0
