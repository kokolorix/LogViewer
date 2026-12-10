<#
.SYNOPSIS
    Deploys a Release build of LogViewer to the pCloud folder.

.DESCRIPTION
    Runs in the post-build step of a Release build, after WriteBuildInfo.ps1:

      1. Ends a LogViewer that runs from the deploy folder: first politely
         (its windows are asked to close), after a few seconds by force.
         Only a process whose executable is the one in the deploy folder,
         not one started from the build output or elsewhere.
      2. Copies LogViewer.exe, retrying while the file is still locked by
         the process that is just ending.
      3. Copies LogViewer.version.json last: the marker must never announce
         an executable that is not there yet.

    Any file that cannot be written fails the build with an MSBuild error.
    A deploy folder that does not exist is skipped with a message: a machine
    without pCloud Drive still builds.

.PARAMETER TargetDir
    Build output folder with LogViewer.exe and the marker.

.PARAMETER ExeName
    File name of the executable, $(TargetFileName).

.PARAMETER DeployDir
    The deploy folder, e.g. P:\Sachen\SW\Tools\LogViewer\x64 (or ...\ARM64).

.NOTES
    Written for Windows PowerShell 5.1 as well as PowerShell 7.
#>

[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)]
    [string] $TargetDir,

    [Parameter(Mandatory = $true)]
    [string] $ExeName,

    [Parameter(Mandatory = $true)]
    [string] $DeployDir
)

Set-StrictMode -Version 2.0
$ErrorActionPreference = 'Stop'

function Write-BuildError
{
    param([string] $Message)

    # MSBuild's message format, so the error shows up in the Error List and fails the build.
    Write-Host ('Deploy.ps1 : error DEPLOY001 : {0}' -f $Message)
}

<#
.SYNOPSIS
    The LogViewer processes whose executable is the given file.
#>
function Get-DeployedProcess
{
    param([string] $ExePath)

    $name = [System.IO.Path]::GetFileNameWithoutExtension($ExePath)
    $result = @()
    foreach ($process in @(Get-Process -Name $name -ErrorAction SilentlyContinue))
    {
        $path = $null
        try
        {
            $path = $process.Path
        }
        catch
        {
            # Another user's process: not ours to end.
        }
        if ($null -ne $path -and [string]::Equals($path, $ExePath, [System.StringComparison]::OrdinalIgnoreCase))
        {
            $result += $process
        }
    }
    return $result
}

<#
.SYNOPSIS
    Ends the LogViewer running from the deploy folder; politely first, then by force.
#>
function Stop-DeployedLogViewer
{
    param([string] $ExePath)

    $processes = @(Get-DeployedProcess -ExePath $ExePath)
    if ($processes.Count -eq 0)
    {
        return $true
    }

    foreach ($process in $processes)
    {
        Write-Host ('Deploy: ending LogViewer {0} from {1}' -f $process.Id, $ExePath)
        # WM_CLOSE to the window; LogViewer saves its window placement and
        # column layout. Should it not end, the force below takes over.
        & taskkill.exe /PID $process.Id > $null 2>&1
    }

    foreach ($process in $processes)
    {
        if (-not $process.WaitForExit(5000))
        {
            Write-Host ('Deploy: LogViewer {0} did not close, ending it by force' -f $process.Id)
            try
            {
                $process.Kill()
            }
            catch
            {
                # Ended in the meantime.
            }
            if (-not $process.WaitForExit(5000))
            {
                Write-BuildError ('LogViewer {0} running from {1} could not be ended.' -f $process.Id, $ExePath)
                return $false
            }
        }
    }
    return $true
}

<#
.SYNOPSIS
    Copies a file, retrying for a while if the target is still locked.
#>
function Copy-WithRetry
{
    param(
        [string] $Source,
        [string] $Destination
    )

    $lastError = ''
    for ($attempt = 1; $attempt -le 20; $attempt++)
    {
        try
        {
            Copy-Item -LiteralPath $Source -Destination $Destination -Force
            return $true
        }
        catch
        {
            $lastError = $_.Exception.Message
            Start-Sleep -Milliseconds 500
        }
    }
    Write-BuildError ("'{0}' could not be written: {1}" -f $Destination, $lastError)
    return $false
}

if (-not (Test-Path -LiteralPath $DeployDir -PathType Container))
{
    Write-Host ("Deploy: '{0}' does not exist, nothing deployed." -f $DeployDir)
    exit 0
}

$exeSource   = Join-Path $TargetDir $ExeName
$exeTarget   = Join-Path $DeployDir $ExeName
$markerName  = 'LogViewer.version.json'
$markerSource = Join-Path $TargetDir $markerName

foreach ($required in @($exeSource, $markerSource))
{
    if (-not (Test-Path -LiteralPath $required -PathType Leaf))
    {
        Write-BuildError ("'{0}' is missing, nothing deployed." -f $required)
        exit 1
    }
}

if (-not (Stop-DeployedLogViewer -ExePath $exeTarget))
{
    exit 1
}

if (-not (Copy-WithRetry -Source $exeSource -Destination $exeTarget))
{
    exit 1
}

# The marker last.
if (-not (Copy-WithRetry -Source $markerSource -Destination (Join-Path $DeployDir $markerName)))
{
    exit 1
}

Write-Host ("Deploy: {0} and {1} copied to {2}." -f $ExeName, $markerName, $DeployDir)
exit 0
