<#
.SYNOPSIS
    Publishes the Release builds of LogViewer as a GitHub release.

.DESCRIPTION
    Called by release\Release.vcxproj after it has built vs\LogViewer.vcxproj
    in Release for x64 and ARM64. Taken over from WinAlign. It

      1. reads the version, commit and dirty state from obj\generated\Version.h,
      2. refuses a dirty tree, a commit that is not on GitHub yet and a tag
         that already exists,
      3. packs each platform into LogViewer.Version.<version>.<platform>.zip
         with the folder <platform>\ holding LogViewer.exe, LogViewer.pdb and
         LogViewer.version.json - the layout the updater of LogViewer expects
         (src\win32\Updater.h),
      4. creates the tag Version<version> on that commit and the release
         "Version <version>" with ReleaseNotes.md as its text and the ZIPs as
         its assets, through the GitHub CLI (gh).

    The ZIPs are kept in bin\release\ below the project folder.

.PARAMETER Root
    The project folder (holds obj\generated\Version.h).

.PARAMETER X64Exe
    The LogViewer.exe of the x64 Release build.

.PARAMETER Arm64Exe
    The LogViewer.exe of the ARM64 Release build.

.PARAMETER NotesPath
    The release notes, Markdown. {version} is replaced by the version.

.PARAMETER Repository
    owner/name on GitHub.

.PARAMETER Draft
    Create the release as a draft: nothing is announced, the updater does not
    see it until it is published on GitHub.

.NOTES
    Needs the GitHub CLI (https://cli.github.com), signed in with "gh auth login".
    Written for Windows PowerShell 5.1 as well as PowerShell 7.
#>

[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)]
    [string] $Root,

    [Parameter(Mandatory = $true)]
    [string] $X64Exe,

    [Parameter(Mandatory = $true)]
    [string] $Arm64Exe,

    [Parameter(Mandatory = $true)]
    [string] $NotesPath,

    [string] $Repository = 'kokolorix/LogViewer',

    [switch] $Draft
)

Set-StrictMode -Version 2.0
$ErrorActionPreference = 'Stop'

function Write-BuildError
{
    param([string] $Message)

    # MSBuild's message format, so the error shows up in the Error List and fails the build.
    Write-Host ('PublishRelease.ps1 : error REL001 : {0}' -f $Message)
}

<#
.SYNOPSIS
    Runs a native program; returns its output, stderr included, as strings.

.DESCRIPTION
    Windows PowerShell 5.1 turns every line a native program writes to stderr
    into an error record, and with $ErrorActionPreference = 'Stop' the first
    one ends the script - "release not found" from gh release view, or the
    progress gh prints, would. The exit code is in $LASTEXITCODE afterwards.
#>
function Invoke-Native
{
    param([string] $File, [string[]] $Arguments)

    $saved = $ErrorActionPreference
    $ErrorActionPreference = 'Continue'
    try
    {
        return @(& $File @Arguments 2>&1 | ForEach-Object { [string] $_ })
    }
    finally
    {
        $ErrorActionPreference = $saved
    }
}

<#
.SYNOPSIS
    The value of a #define in Version.h, or $null.
#>
function Get-Define
{
    param([string] $Text, [string] $Name)

    if ($Text -match ('(?m)^#define\s+{0}\s+"?([^"\r\n]*)"?\s*$' -f [regex]::Escape($Name)))
    {
        return $Matches[1].Trim()
    }
    return $null
}

<#
.SYNOPSIS
    The GitHub CLI: from PATH, else from its default install folder.
#>
function Find-GitHubCli
{
    $command = Get-Command 'gh' -ErrorAction SilentlyContinue
    if ($null -ne $command)
    {
        return $command.Source
    }
    foreach ($folder in @($env:ProgramFiles, ${env:ProgramFiles(x86)}, $env:LOCALAPPDATA))
    {
        if ([string]::IsNullOrEmpty($folder)) { continue }
        foreach ($candidate in @((Join-Path $folder 'GitHub CLI\gh.exe'), (Join-Path $folder 'Programs\GitHub CLI\gh.exe')))
        {
            if (Test-Path -LiteralPath $candidate) { return $candidate }
        }
    }
    return $null
}

<#
.SYNOPSIS
    Packs one platform: <platform>\LogViewer.exe, .pdb and .version.json.
#>
function New-PlatformZip
{
    param([string] $ExePath, [string] $Platform, [string] $Version, [string] $Commit, [string] $ZipPath)

    $folder = Split-Path -Parent $ExePath
    $marker = Join-Path $folder 'LogViewer.version.json'
    if (-not (Test-Path -LiteralPath $ExePath))
    {
        throw ('{0}: {1} is missing.' -f $Platform, $ExePath)
    }
    if (-not (Test-Path -LiteralPath $marker))
    {
        throw ('{0}: {1} is missing; it is written by the post-build step of a Release build.' -f $Platform, $marker)
    }

    # The marker must describe this very build, or the updater rejects it.
    $stamp = Get-Content -LiteralPath $marker -Raw | ConvertFrom-Json
    if ($stamp.version -ne $Version)
    {
        throw ('{0}: the marker names version {1}, Version.h {2}. Rebuild.' -f $Platform, $stamp.version, $Version)
    }
    if (-not $Commit.StartsWith([string] $stamp.commit))
    {
        throw ('{0}: the marker names commit {1}, Version.h {2}. Rebuild.' -f $Platform, $stamp.commit, $Commit)
    }

    $files = @($ExePath, $marker)
    $pdb = [System.IO.Path]::ChangeExtension($ExePath, '.pdb')
    if (Test-Path -LiteralPath $pdb)
    {
        $files += $pdb
    }

    if (Test-Path -LiteralPath $ZipPath)
    {
        Remove-Item -LiteralPath $ZipPath -Force
    }
    # ZipArchive directly: Compress-Archive of PowerShell 5.1 writes '\' into entry names.
    $zip = [System.IO.Compression.ZipFile]::Open($ZipPath, [System.IO.Compression.ZipArchiveMode]::Create)
    try
    {
        foreach ($file in $files)
        {
            $entry = '{0}/{1}' -f $Platform, [System.IO.Path]::GetFileName($file)
            [void] [System.IO.Compression.ZipFileExtensions]::CreateEntryFromFile(
                $zip, $file, $entry, [System.IO.Compression.CompressionLevel]::Optimal)
        }
    }
    finally
    {
        $zip.Dispose()
    }
    Write-Host ('Release: {0}' -f $ZipPath)
}

try
{
    Add-Type -AssemblyName System.IO.Compression
    Add-Type -AssemblyName System.IO.Compression.FileSystem

    # --- Version and tree --------------------------------------------------
    $header = Join-Path $Root 'obj\generated\Version.h'
    if (-not (Test-Path -LiteralPath $header))
    {
        throw ('{0} is missing; build LogViewer first.' -f $header)
    }
    $text = Get-Content -LiteralPath $header -Raw
    $version = Get-Define $text 'VER_VERSION_STR'
    $commit = Get-Define $text 'VER_COMMIT_FULL'
    $dirty = Get-Define $text 'VER_DIRTY'
    if ([string]::IsNullOrEmpty($version) -or [string]::IsNullOrEmpty($commit) -or $commit -eq 'unknown')
    {
        throw ('{0} names no version or commit.' -f $header)
    }
    if ($dirty -ne '0')
    {
        throw ('The working tree has uncommitted changes, so the binaries do not match commit {0}. Commit or stash them first.' -f $commit.Substring(0, 7))
    }

    # GitHub creates the tag on the commit, so it must be there already.
    $remote = Invoke-Native 'git' @('-C', $Root, 'branch', '-r', '--contains', $commit)
    if ($LASTEXITCODE -ne 0 -or [string]::IsNullOrWhiteSpace(($remote | Out-String)))
    {
        throw ('Commit {0} is on no remote branch yet. Push it first.' -f $commit.Substring(0, 7))
    }

    # --- Release notes -----------------------------------------------------
    if (-not (Test-Path -LiteralPath $NotesPath))
    {
        throw ('{0} is missing.' -f $NotesPath)
    }
    $notes = (Get-Content -LiteralPath $NotesPath -Raw -Encoding UTF8)
    if ([string]::IsNullOrWhiteSpace($notes))
    {
        throw ('{0} is empty; write what is new in {1}.' -f $NotesPath, $version)
    }
    $notes = $notes.Replace('{version}', $version)

    # --- GitHub ------------------------------------------------------------
    $gh = Find-GitHubCli
    if ($null -eq $gh)
    {
        throw 'The GitHub CLI (gh) was not found. Install it from https://cli.github.com and sign in with "gh auth login".'
    }
    $tag = 'Version{0}' -f $version
    [void] (Invoke-Native $gh @('release', 'view', $tag, '--repo', $Repository))
    if ($LASTEXITCODE -eq 0)
    {
        throw ('The release {0} exists already. A new commit gives a new version.' -f $tag)
    }

    # --- Assets ------------------------------------------------------------
    $outDir = Join-Path $Root 'bin\release'
    New-Item -ItemType Directory -Force -Path $outDir | Out-Null
    $assets = @()
    foreach ($platform in @(@{ Name = 'x64'; Exe = $X64Exe }, @{ Name = 'ARM64'; Exe = $Arm64Exe }))
    {
        $zipPath = Join-Path $outDir ('LogViewer.Version.{0}.{1}.zip' -f $version, $platform.Name)
        New-PlatformZip -ExePath $platform.Exe -Platform $platform.Name -Version $version -Commit $commit -ZipPath $zipPath
        $assets += $zipPath
    }

    $notesFile = Join-Path $outDir ('ReleaseNotes.{0}.md' -f $version)
    # UTF-8 without BOM: gh takes the file as it is.
    [System.IO.File]::WriteAllText($notesFile, $notes, (New-Object System.Text.UTF8Encoding($false)))

    $arguments = @('release', 'create', $tag) + $assets + @(
        '--repo', $Repository,
        '--target', $commit,
        '--title', ('Version {0}' -f $version),
        '--notes-file', $notesFile)
    if ($Draft)
    {
        $arguments += '--draft'
    }
    Write-Host ('Release: creating {0} on {1} at {2}' -f $tag, $Repository, $commit.Substring(0, 7))
    $output = Invoke-Native $gh $arguments
    $code = $LASTEXITCODE
    foreach ($line in $output)
    {
        Write-Host ('Release: {0}' -f $line)
    }
    if ($code -ne 0)
    {
        throw ('gh release create failed (exit code {0}). Is gh signed in ("gh auth status")?' -f $code)
    }
    exit 0
}
catch
{
    Write-BuildError $_.Exception.Message
    exit 1
}
