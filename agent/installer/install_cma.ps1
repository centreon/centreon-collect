#Requires -Version 5.1

<#
.SYNOPSIS
    Download and install Centreon Monitoring Agent
.DESCRIPTION
    This script downloads the latest Centreon Monitoring Agent installer from GitHub
    and executes it with the specified parameters.
.PARAMETER UpdateOnly
    Upgrade the binaries of an installed agent and keep its configuration: the installer
    is run with /UPDATEONLY, -Endpoint and -Token are not needed, and the services of the
    installed instances are restarted. Fails when the agent is not installed. Only the
    agent component is updated unless -Components says otherwise.
.PARAMETER Version
    The version series to install, for example "26.10", "25.10" or "24.10" (default: "26.10").
    "-latest" is appended when missing. The latest released agent of the series is installed.
.PARAMETER Token
    Authentication token. If not provided or empty, the script will prompt for it.
.PARAMETER Endpoint
    Agent endpoint URL
.PARAMETER HostName
    Host name (if not provided, uses Windows hostname)
.PARAMETER Components
    Components to install (default: "agent,plugins" - both are installed if not specified)
.PARAMETER CommonName
    Common name for certificate
.PARAMETER Fingerprint
    Certificate fingerprint
.PARAMETER Reverse
    Enable reverse connection
.PARAMETER Encryption
    Enable encryption
.PARAMETER Cert
    Certificate file path
.PARAMETER Key
    Private key file path
.PARAMETER CA
    CA certificate file path
.PARAMETER LogType
    Log type (file, eventlog, etc.)
.PARAMETER LogFile
    Log file path
.PARAMETER LogLevel
    Log level (trace, debug, info, warning, error, critical)
.PARAMETER MaxFileSize
    Maximum log file size
.PARAMETER MaxNumber
    Maximum number of log files
.PARAMETER CustomCheckFile
    Custom check configuration
.PARAMETER PluginSrc
    Plugin source path
.PARAMETER HostTemplate
    Template source
.EXAMPLE
    .\install_cma.ps1 -UpdateOnly
    Upgrade the installed agent to the latest release of the default series, keeping its configuration.
.EXAMPLE
    .\install-centreon-agent.ps1 -Endpoint "h:1"
    Minimal installation with just endpoint and token (prompted). Host defaults to Windows hostname, both agent and plugins installed.
.EXAMPLE
    .\install-centreon-agent.ps1 -Token "mytoken" -Endpoint "https://centreon.example.com"
    Installation with token provided as parameter, using default hostname and components.
.EXAMPLE
    .\install-centreon-agent.ps1 -Token "mytoken" -Endpoint "https://centreon.example.com" -HostName "myhost" -LogLevel "info"
    Full installation with custom hostname and log level.
.EXAMPLE
    .\install-centreon-agent.ps1 -Version "24.10" -Endpoint "https://centreon.example.com" -HostName "myhost"
    Installation using a specific version series (24.10 instead of the default 26.10).
.EXAMPLE
    .\install-centreon-agent.ps1 -Endpoint "h:1" -LogFile "C:\Program Files\Centreon\agent.log"
    A value with spaces must be quoted. From cmd.exe (powershell -File ...), use double quotes: single quotes do not quote there.
#>

# No positional parameters: an unquoted value with spaces is refused instead of
# having its next word silently bound to -Version or -Token.
[CmdletBinding(PositionalBinding=$false, DefaultParameterSetName='Install')]
param(
    # -UpdateOnly and -Endpoint are in different parameter sets: an update keeps the
    # existing configuration, so it does not need an endpoint.
    [Parameter(Mandatory=$true, ParameterSetName='Update')]
    [switch]$UpdateOnly,

    [Parameter(Mandatory=$false)]
    [string]$Version = "26.10",
    
    [Parameter(Mandatory=$false)]
    [string]$Token = "",
    
    [Parameter(Mandatory=$true, ParameterSetName='Install')]
    [string]$Endpoint = "",
    
    [Parameter(Mandatory=$false)]
    [string]$HostName = "",
    
    [Parameter(Mandatory=$false)]
    [string]$Components = "",
    
    [Parameter(Mandatory=$false)]
    [string]$CommonName = "",
    
    [Parameter(Mandatory=$false)]
    [string]$Fingerprint = "",
    
    [Parameter(Mandatory=$false)]
    [string]$Reverse = "",
    
    [Parameter(Mandatory=$false)]
    [string]$Encryption = "full",
    
    [Parameter(Mandatory=$false)]
    [string]$Cert = "",
    
    [Parameter(Mandatory=$false)]
    [string]$Key = "",
    
    [Parameter(Mandatory=$false)]
    [string]$CA = "",
    
    [Parameter(Mandatory=$false)]
    [string]$LogType = "",
    
    [Parameter(Mandatory=$false)]
    [string]$LogFile = "",
    
    [Parameter(Mandatory=$false)]
    [string]$LogLevel = "",
    
    [Parameter(Mandatory=$false)]
    [string]$MaxFileSize = "10",
    
    [Parameter(Mandatory=$false)]
    [string]$MaxNumber = "10",
    
    [Parameter(Mandatory=$false)]
    [string]$CustomCheckFile = "",
    
    [Parameter(Mandatory=$false)]
    [string]$PluginSrc = "",

    [Parameter(Mandatory=$false)]
    [string]$HostTemplate = ""
    
)

# GitHub repository information
$GitHubOwner = "centreon"
$GitHubRepo = "centreon-collect"
$TempDir = Join-Path $env:TEMP "centreon-agent-installer"

# Function to write log messages
function Write-Log {
    param(
        [string]$Message,
        [string]$Level = "INFO"
    )
    $timestamp = Get-Date -Format "yyyy-MM-dd HH:mm:ss"
    Write-Host "[$timestamp] [$Level] $Message"
}

# Function to get the highest centreon-monitoring-agent-<Series>.<patch> tag
# whose GitHub release (not a pre-release) holds the Windows installer
function Get-LatestReleasedCMATag {
    param(
        [array]$Tags,
        [string]$Series
    )

    $prefix = "centreon-monitoring-agent-$Series."
    # Each candidate costs an API call (60 per hour without authentication)
    $maxCandidates = 5
    $candidates = $Tags | Where-Object { $_.name.StartsWith($prefix) } | ForEach-Object {
        $patch = $_.name.Substring($prefix.Length)
        if ($patch -match '^\d+$') {
            [pscustomobject]@{ Name = $_.name; Patch = [int]$patch }
        }
    } | Sort-Object -Property Patch -Descending | Select-Object -First $maxCandidates

    if (-not $candidates) {
        throw "No $prefix<patch> tag found in $GitHubOwner/$GitHubRepo"
    }

    foreach ($candidate in $candidates) {
        $releaseUrl = "https://api.github.com/repos/$GitHubOwner/$GitHubRepo/releases/tags/$($candidate.Name)"
        Write-Log "Checking release: $releaseUrl"
        try {
            $release = Invoke-RestMethod -Uri $releaseUrl -Method Get -Headers @{
                "Accept" = "application/vnd.github.v3+json"
                "User-Agent" = "PowerShell-CentreonInstaller"
            }
        }
        catch {
            # Only a missing release moves on to an older tag: any other error
            # (rate limit, network) would install an older agent silently.
            $err = $_
            $status = $null
            if ($err.Exception.Response) { $status = [int]$err.Exception.Response.StatusCode }
            if ($status -eq 404) {
                Write-Log "No GitHub release for tag $($candidate.Name), skipped" -Level "WARNING"
                continue
            }
            $statusText = if ($status) { "HTTP $status" } else { "no response" }
            $hint = ""
            if ($status -eq 403 -or $status -eq 429) {
                $hint = " GitHub allows 60 unauthenticated API calls per hour per IP address: retry later."
            }
            throw "GitHub API call failed for $releaseUrl ($statusText): $err.$hint"
        }

        if ($release.prerelease) {
            Write-Log "Release $($candidate.Name) is a pre-release, skipped" -Level "WARNING"
            continue
        }

        $assetName = "$($candidate.Name).exe"
        if ($release.assets | Where-Object { $_.name -eq $assetName }) {
            return $candidate.Name
        }
        Write-Log "Release $($candidate.Name) has no $assetName, skipped" -Level "WARNING"
    }

    $names = ($candidates | ForEach-Object { $_.Name }) -join ", "
    throw "None of the tags $names has a published GitHub release (not a pre-release) with its .exe installer; only the $maxCandidates highest $prefix<patch> tags are checked"
}

# Function to get the CMA version from a tag
function Get-CMAVersion {
    param(
        [string]$TagName
    )
    
    try {
        Write-Log "Fetching tag information for: $TagName"
        
        # Append "-latest" if not already present
        if (-not $TagName.EndsWith("-latest")) {
            $TagName = "$TagName-latest"
            Write-Log "Using tag: $TagName"
        }
        
        # Get the commit SHA for the tag
        $tagUrl = "https://api.github.com/repos/$GitHubOwner/$GitHubRepo/git/refs/tags/$TagName"
        Write-Log "Tag URL: $tagUrl"
        $tagResponse = Invoke-RestMethod -Uri $tagUrl -Method Get -Headers @{
            "Accept" = "application/vnd.github.v3+json"
            "User-Agent" = "PowerShell-CentreonInstaller"
        }
        # An annotated tag points to a tag object, not to the commit that the
        # tags endpoint reports: follow it (and nested tags) to the commit.
        $tagObject = $tagResponse.object
        $maxDepth = 5
        $depth = 0
        while ($tagObject.type -eq "tag") {
            if ($depth -ge $maxDepth) {
                throw "Tag $TagName has more than $maxDepth nested annotated tags, stopped at tag object $($tagObject.sha)"
            }
            Write-Log "Dereferencing annotated tag object: $($tagObject.url)"
            try {
                $tagObject = (Invoke-RestMethod -Uri $tagObject.url -Method Get -Headers @{
                    "Accept" = "application/vnd.github.v3+json"
                    "User-Agent" = "PowerShell-CentreonInstaller"
                }).object
            }
            catch {
                throw "GitHub API call failed for $($tagObject.url): $_"
            }
            $depth++
        }
        if ($tagObject.type -ne "commit") {
            $type = if ($tagObject.type) { $tagObject.type } else { "<none>" }
            throw "Tag $TagName does not resolve to a commit (object type: $type, from $tagUrl)"
        }
        $commitSha = $tagObject.sha

        Write-Log "Commit SHA: $commitSha"
        
        # Get all tags for this commit (with pagination)
        $tagsUrl = "https://api.github.com/repos/$GitHubOwner/$GitHubRepo/tags"
        Write-Log "Tags URL: $tagsUrl"
        $allTags = @()
        $page = 1
        $perPage = 100

        # Loop to fetch all tags with pagination
        do {
            $paginatedUrl = "$tagsUrl" + "?per_page=$perPage" + "&page=$page"
            Write-Log "Fetching tags page $page from: $paginatedUrl"
            
            try {
                $tagsResponse = Invoke-RestMethod -Uri $paginatedUrl -Method Get -Headers @{
                    "Accept" = "application/vnd.github.v3+json"
                    "User-Agent" = "PowerShell-CentreonInstaller"
                }
            }
            catch {
                Write-Log "Error fetching page $page : $_" -Level "ERROR"
                throw
            }
            
            if ($tagsResponse.Count -gt 0) {
                $allTags += $tagsResponse
                $page++
            }
        } while ($tagsResponse.Count -eq $perPage)
        
        Write-Log "Total tags fetched: $($allTags.Count)"
        
        # Find all tags for this commit
        $matchingTags = $allTags | Where-Object { $_.commit.sha -eq $commitSha }
        
        if ($matchingTags) {
            Write-Log "Tags found for commit $commitSha :"
            foreach ($tag in $matchingTags) {
                Write-Log "  - $($tag.name)"
            }
        } else {
            Write-Log "No tags found for commit $commitSha" -Level "WARNING"
        }
        
        # Find the centreon-monitoring-agent tag
        $cmaTag = $matchingTags | Where-Object {
            $_.name -like "centreon-monitoring-agent-*"
        } | Select-Object -First 1

        if ($null -ne $cmaTag) {
            $cmaVersion = $cmaTag.name
        } else {
            # A release can ship without a new agent: the commit of the -latest
            # tag then has no centreon-monitoring-agent tag.
            Write-Log "No centreon-monitoring-agent tag on commit $commitSha, looking for the latest released agent of the series" -Level "WARNING"
            $series = $TagName -replace '-latest$', ''
            $cmaVersion = Get-LatestReleasedCMATag -Tags $allTags -Series $series
        }

        Write-Log "Found CMA version: $cmaVersion" -Level "SUCCESS"
        
        return $cmaVersion
    }
    catch {
        Write-Log "Error getting CMA version: $_" -Level "ERROR"
        throw
    }
}

# Function to download the installer
function Download-Installer {
    param(
        [string]$CMAVersion
    )
    
    try {
        # Extract version number from tag (e.g., centreon-monitoring-agent-25.10.1 -> 25.10.1)
        if ($CMAVersion -match "centreon-monitoring-agent-(.+)") {
            $versionNumber = $Matches[1]
        } else {
            throw "Invalid CMA version format: $CMAVersion"
        }
        
        # Construct download URL
        $downloadUrl = "https://github.com/$GitHubOwner/$GitHubRepo/releases/download/$CMAVersion/centreon-monitoring-agent-$versionNumber.exe"
        $installerPath = Join-Path $TempDir "centreon-monitoring-agent-$versionNumber.exe"
        
        Write-Log "Download URL: $downloadUrl"
        Write-Log "Installer path: $installerPath"
        
        # Create temp directory if it doesn't exist
        if (-not (Test-Path $TempDir)) {
            New-Item -ItemType Directory -Path $TempDir | Out-Null
        }
        
        # Download the installer with retry logic
        Write-Log "Downloading installer..."
        $maxRetries = 3
        $retryCount = 0
        $downloadSuccess = $false
        
        while (-not $downloadSuccess -and $retryCount -lt $maxRetries) {
            try {
                if ($retryCount -gt 0) {
                    $waitTime = [Math]::Pow(2, $retryCount)
                    Write-Log "Retry attempt $retryCount of $maxRetries after $waitTime seconds..." -Level "WARNING"
                    Start-Sleep -Seconds $waitTime
                }
                
                $ProgressPreference = 'SilentlyContinue'
                Invoke-WebRequest -Uri $downloadUrl -OutFile $installerPath -UseBasicParsing -TimeoutSec 300
                $ProgressPreference = 'Continue'
                
                if (Test-Path $installerPath) {
                    $fileSize = (Get-Item $installerPath).Length
                    if ($fileSize -gt 0) {
                        $fileSizeMB = $fileSize / 1MB
                        Write-Log "Installer downloaded successfully ($([math]::Round($fileSizeMB, 2)) MB)" -Level "SUCCESS"
                        $downloadSuccess = $true
                    } else {
                        throw "Downloaded file is empty"
                    }
                }
            }
            catch {
                $retryCount++
                if ($retryCount -ge $maxRetries) {
                    throw "Download failed after $maxRetries attempts: $_"
                }
                Write-Log "Download attempt failed: $_" -Level "WARNING"
            }
        }
        
        if (-not $downloadSuccess) {
            throw "Failed to download installer after $maxRetries attempts"
        }
        
        return $installerPath
    }
    catch {
        Write-Log "Error downloading installer: $_" -Level "ERROR"
        throw
    }
}

# Function to format one installer argument as /NAME="value".
# Start-Process joins -ArgumentList with spaces without quoting, so an unquoted
# value with spaces (C:\Program Files\...) would reach the installer cut at the
# first space. Quotes typed in the value are removed so they are not doubled.
function Format-InstallerArg {
    param(
        [string]$Name,
        [string]$Value
    )
    $unquoted = $Value -replace '"', ''
    return "/$Name=`"$unquoted`""
}

# Function to tell whether the agent is installed: the Inno Setup uninstall key
# of the installer (AppId of installer.iss.in), read in the 64-bit registry view
function Test-AgentInstalled {
    $baseKey = [Microsoft.Win32.RegistryKey]::OpenBaseKey([Microsoft.Win32.RegistryHive]::LocalMachine, [Microsoft.Win32.RegistryView]::Registry64)
    try {
        $key = $baseKey.OpenSubKey('Software\Microsoft\Windows\CurrentVersion\Uninstall\{D80E49AC-E863-41E6-A157-54AB2960FFC8}_is1')
        if ($null -eq $key) { return $false }
        $key.Close()
        return $true
    }
    finally {
        $baseKey.Close()
    }
}

# Function to build the installer arguments of an update: the installer keeps the
# configuration of the installed instances and restarts their services
function Build-UpdateInstallerArgs {
    $components = if ($Components) { $Components } else { "agent" }
    return @(
        "/VERYSILENT",
        "/SUPPRESSMSGBOXES",
        "/NORESTART",
        "/UPDATEONLY",
        (Format-InstallerArg "COMPONENTS" $components)
    )
}

# Function to build installer arguments
function Build-InstallerArgs {
    $args = @()
    
    # Add silent installation flag
    $args += "/VERYSILENT"
    
    # Add all other parameters if they are provided (in key=value format)
    if ($Endpoint) { $args += Format-InstallerArg "ENDPOINT" $Endpoint }
    if ($HostName) { $args += Format-InstallerArg "HOST" $HostName }
    if ($Components) { $args += Format-InstallerArg "COMPONENTS" $Components }
    if ($CommonName) { $args += Format-InstallerArg "COMMONNAME" $CommonName }
    if ($Fingerprint) { $args += Format-InstallerArg "FINGERPRINT" $Fingerprint }
    if ($Token) { $args += Format-InstallerArg "TOKEN" $Token }
    if ($Reverse) { $args += Format-InstallerArg "REVERSE" $Reverse }
    if ($Encryption) { $args += Format-InstallerArg "ENCRYPTION" $Encryption }
    if ($Cert) { $args += Format-InstallerArg "CERT" $Cert }
    if ($Key) { $args += Format-InstallerArg "KEY" $Key }
    if ($CA) { $args += Format-InstallerArg "CA" $CA }
    if ($LogType) { $args += Format-InstallerArg "LOGTYPE" $LogType }
    if ($LogFile) { $args += Format-InstallerArg "LOGFILE" $LogFile }
    if ($LogLevel) { $args += Format-InstallerArg "LOGLEVEL" $LogLevel }
    if ($MaxFileSize) { $args += Format-InstallerArg "MAXFILESIZE" $MaxFileSize }
    if ($MaxNumber) { $args += Format-InstallerArg "MAXNUMBER" $MaxNumber }
    if ($CustomCheckFile) { $args += Format-InstallerArg "CUSTOMCHECKFILE" $CustomCheckFile }
    if ($HostTemplate) { $args += Format-InstallerArg "HOSTTEMPLATE" $HostTemplate }
    if ($PluginSrc) { $args += Format-InstallerArg "PLUGINSRC" $PluginSrc }
    
    return $args
}

# Function to execute the installer
function Install-CentreonAgent {
    param(
        [string]$InstallerPath,
        [array]$Arguments
    )
    
    try {
        Write-Log "Starting installer..."
        Write-Log "Command: $InstallerPath $($Arguments -join ' ')"
        
        $process = Start-Process -FilePath $InstallerPath -ArgumentList $Arguments -Wait -PassThru -NoNewWindow
        
        if ($process.ExitCode -eq 0) {
            Write-Log "Centreon Monitoring Agent installed successfully" -Level "SUCCESS"
        } else {
            Write-Log "Installation completed with exit code: $($process.ExitCode)" -Level "ERROR"
            # Read the log file installer_output.log if it exists
            $logFilePath = Join-Path $TempDir "installer_output.log"
            if (Test-Path $logFilePath) {
                Write-Log "Installer log output:" -Level "INFO"
                Get-Content $logFilePath | ForEach-Object { Write-Log $_ -Level "ERROR" }
            }
        }
        
        return $process.ExitCode
    }
    catch {
        Write-Log "Error executing installer: $_" -Level "ERROR"
        throw
    }
}

# Main script execution
try {
    Write-Log "=== Centreon Monitoring Agent Installation Script ===" -Level "INFO"
    Write-Log "Version tag: $Version"
    
    if ($UpdateOnly -and -not (Test-AgentInstalled)) {
        throw "Cannot update: the Centreon Monitoring Agent is not installed. Run the script without -UpdateOnly to install it."
    }

    # Prompt for token if not provided (an update keeps the existing configuration)
    if (-not $UpdateOnly -and [string]::IsNullOrWhiteSpace($Token)) {
        Write-Host ""
        Write-Host "Please retrieve an authentication token from 'Administration > Authentication Tokens' and paste it here." -ForegroundColor Yellow
        Write-Host ""
        $Token = Read-Host -Prompt "Enter authentication token"
        
        if ([string]::IsNullOrWhiteSpace($Token)) {
            throw "Authentication token is required"
        }
    }
    
    # Get CMA version from GitHub
    $cmaVersion = Get-CMAVersion -TagName $Version
    
    # Download installer
    $installerPath = Download-Installer -CMAVersion $cmaVersion
    
    # Set hostname to machine name if not provided
    if (-not $UpdateOnly -and [string]::IsNullOrWhiteSpace($HostName)) {
        $HostName = $env:COMPUTERNAME
        Write-Log "No hostname provided, using machine name: $HostName"
    }
    
    # Build installer arguments
    if ($UpdateOnly) {
        $installerArgs = Build-UpdateInstallerArgs
    } else {
        $installerArgs = Build-InstallerArgs
    }
    
    # Execute installer
    $exitCode = Install-CentreonAgent -InstallerPath $installerPath -Arguments $installerArgs
    
    Write-Log "=== Script execution completed ===" -Level "INFO"
    exit $exitCode
}
catch {
    Write-Log "Fatal error: $_" -Level "ERROR"
    Write-Log $_.ScriptStackTrace -Level "ERROR"
    exit 1
}
finally {

}
