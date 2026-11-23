<#
.SYNOPSIS
    Installs or updates the Net Team Session Manager (Network Designer) from GitHub.

.DESCRIPTION
    1. Asks where to install and which part (client, server or both), unless given.
    2. Checks the prerequisites. For each missing one it asks whether to install it
       (into a folder you choose), to use an existing installation in another folder,
       or to skip it:
         Git                      optional; without it a ZIP snapshot is downloaded
         Python 3.11+             server (and for installing Qt)
         Docker Desktop           server (PostgreSQL runs in a container)
         Visual Studio C++ tools  client build (incl. "C++ CMake tools")
         Qt 6 + Qt WebSockets     client build (MSVC 2022 64-bit)
    3. Gets the latest version of the branch from GitHub (git clone / pull, or ZIP).
    4. Server: Python virtual environment backend\.venv with the backend packages,
       PostgreSQL container, database created / migrated, start-up self-test.
    5. Client: Release build of the desktop app with its Qt runtime, start-up self-test.
    6. Writes netteam.config.cmd (the tool folders, used by the start scripts) and
       creates desktop shortcuts.

    Run it again at any time to update an installation to the latest version.

.EXAMPLE
    powershell -ExecutionPolicy Bypass -File install.ps1
.EXAMPLE
    .\install.ps1 -InstallDir D:\Tools\NetTeam -Component Client
.EXAMPLE
    .\install.ps1 -Unattended -InstallPrerequisites    # no questions; install what is missing
#>
[CmdletBinding()]
param(
    [string]$InstallDir,
    [string]$RepoUrl = 'https://github.com/iosefgur/NetTeamSessionMgr.git',
    [string]$Branch = 'main',
    [ValidateSet('All', 'Client', 'Server')]
    [string]$Component,
    [string]$QtDir = $env:QT_DIR,
    [string]$QtVersion = '6.8.3',
    # Install missing prerequisites without asking (into their default folders).
    [switch]$InstallPrerequisites,
    # Never ask anything: defaults everywhere; missing prerequisites are an error
    # unless -InstallPrerequisites is given too.
    [switch]$Unattended,
    # Download a ZIP snapshot from GitHub even if Git is installed.
    [switch]$NoGit,
    # Keep the files in -InstallDir as they are (no clone / pull / download).
    [switch]$NoUpdate,
    [switch]$NoShortcuts,
    # Skip the start-up checks of the server and client at the end.
    [switch]$NoSelfTest
)

$ErrorActionPreference = 'Stop'
[Net.ServicePointManager]::SecurityProtocol = [Net.ServicePointManager]::SecurityProtocol -bor [Net.SecurityProtocolType]::Tls12
$interactive = (-not $Unattended) -and [Environment]::UserInteractive -and ($Host.Name -eq 'ConsoleHost')
$problems = New-Object System.Collections.Generic.List[string]
$summary = New-Object System.Collections.Generic.List[string]
$extraPath = New-Object System.Collections.Generic.List[string]   # folders the start scripts need on PATH

function Step([string]$text) { Write-Host "`n==> $text" -ForegroundColor Cyan }
function Ok([string]$text) { Write-Host "    OK  $text" -ForegroundColor Green }
function Warn([string]$text) { Write-Host "    !!  $text" -ForegroundColor Yellow }
function Info([string]$text) { Write-Host "        $text" }
function Have([string]$exe) { [bool](Get-Command $exe -ErrorAction SilentlyContinue) }

function Invoke-Checked([string]$what, [scriptblock]$block) {
    & $block
    if ($LASTEXITCODE -ne 0) { throw "$what failed (exit code $LASTEXITCODE)" }
}

# Runs a cmd.exe command line (batch files). Start-Process passes the string verbatim,
# which avoids the different quoting rules of Windows PowerShell 5.1 and PowerShell 7.
function Invoke-Cmd([string]$what, [string]$commandLine) {
    $p = Start-Process -FilePath $env:ComSpec -ArgumentList "/d /c `"$commandLine`"" -NoNewWindow -Wait -PassThru
    if ($p.ExitCode -ne 0) { throw "$what failed (exit code $($p.ExitCode))" }
}

function Update-SessionPath {
    $machine = [Environment]::GetEnvironmentVariable('Path', 'Machine')
    $user = [Environment]::GetEnvironmentVariable('Path', 'User')
    $env:Path = (@($extraPath) + @($machine, $user)) -join ';'
}

function Add-SessionPath([string]$dir) {
    if ($dir -and (Test-Path $dir) -and -not $extraPath.Contains($dir)) { $extraPath.Add($dir) }
    Update-SessionPath
}

# ---------------------------------------------------------------------------
# Questions
# ---------------------------------------------------------------------------
function Ask([string]$question, [string]$default) {
    if (-not $interactive) { return $default }
    $suffix = ''
    if ($default) { $suffix = " [$default]" }
    $answer = Read-Host "$question$suffix"
    if ([string]::IsNullOrWhiteSpace($answer)) { return $default }
    return $answer.Trim().Trim('"')
}

function Ask-YesNo([string]$question, [bool]$default = $true) {
    if (-not $interactive) { return $default }
    $hint = 'y/N'
    if ($default) { $hint = 'Y/n' }
    while ($true) {
        $a = Read-Host "$question [$hint]"
        if ([string]::IsNullOrWhiteSpace($a)) { return $default }
        switch -Regex ($a.Trim()) { '^(y|yes)$' { return $true } '^(n|no)$' { return $false } }
    }
}

function Ask-Choice([string]$question, [string[]]$keys, [string]$default) {
    if (-not $interactive) { return $default }
    while ($true) {
        $a = Read-Host "$question [$default]"
        if ([string]::IsNullOrWhiteSpace($a)) { return $default }
        $a = $a.Trim().Substring(0, 1).ToUpper()
        if ($keys -contains $a) { return $a }
    }
}

function Ask-Folder([string]$question, [string]$default) {
    while ($true) {
        $dir = Ask $question $default
        if ($dir) {
            try { return [IO.Path]::GetFullPath([Environment]::ExpandEnvironmentVariables($dir)) } catch { Warn "not a valid folder: $dir" }
        }
        if (-not $interactive) { return $null }
    }
}

# For a missing prerequisite: install it (into a folder), locate an existing one, or skip.
# $install / $locate receive the chosen folder. Returns after the action; the caller re-detects.
function Resolve-Missing([string]$name, [string]$why, [string]$defaultDir, [scriptblock]$install,
                         [scriptblock]$locate, [string]$manual) {
    Warn "$name was not found. $why"
    if (-not $interactive) {
        if ($InstallPrerequisites) { & $install $defaultDir } else { $problems.Add("${name}: $manual") }
        return
    }
    $choice = Ask-Choice "        [I]nstall it, [L]ocate an existing installation, or [S]kip" @('I', 'L', 'S') 'I'
    if ($choice -eq 'I') {
        $dir = Ask-Folder "        Install $name into" $defaultDir
        try { & $install $dir } catch { Warn "installing $name failed: $($_.Exception.Message)" }
    } elseif ($choice -eq 'L') {
        $dir = Ask-Folder "        Folder of the existing $name" ''
        if ($dir) { & $locate $dir }
    } else {
        $problems.Add("${name}: $manual")
    }
}

function Install-WithWinget([string]$id, [string[]]$extra) {
    if (-not (Have 'winget')) {
        throw "winget (App Installer from the Microsoft Store) is not available: install $id manually"
    }
    Info "installing $id with winget (Windows may ask for administrator permission)..."
    $wingetArgs = @('install', '--id', $id, '-e', '--accept-package-agreements', '--accept-source-agreements') + $extra
    & winget @wingetArgs
    # winget also returns non-zero for "already installed"; the caller re-detects instead.
    Update-SessionPath
}

# ---------------------------------------------------------------------------
# Detection
# ---------------------------------------------------------------------------
function Find-Git {
    $cmd = Get-Command git -ErrorAction SilentlyContinue
    if ($cmd) { return $cmd.Source }
    foreach ($p in @("$env:ProgramFiles\Git\cmd\git.exe", "$env:LOCALAPPDATA\Programs\Git\cmd\git.exe")) {
        if (Test-Path $p) { Add-SessionPath (Split-Path $p); return $p }
    }
    return $null
}

function Test-Python([string]$exe) {
    if (-not $exe -or -not (Test-Path $exe)) { return $null }
    $out = & $exe -c "import sys; print(sys.executable if sys.version_info >= (3, 11) else '')" 2>$null
    if ($LASTEXITCODE -eq 0 -and $out) { return ($out | Select-Object -First 1).Trim() }
    return $null
}

function Find-Python {
    foreach ($launcher in @('py -3', 'python')) {
        $parts = $launcher -split ' '
        if (Have $parts[0]) {
            $rest = @($parts | Select-Object -Skip 1)
            $out = & $parts[0] @rest -c "import sys; print(sys.executable if sys.version_info >= (3, 11) else '')" 2>$null
            if ($LASTEXITCODE -eq 0 -and $out) { return ($out | Select-Object -First 1).Trim() }
        }
    }
    $dirs = @("$env:LOCALAPPDATA\Programs\Python", $env:ProgramFiles)
    foreach ($d in $dirs) {
        $found = Get-ChildItem $d -Directory -Filter 'Python3*' -ErrorAction SilentlyContinue |
            Sort-Object Name -Descending | ForEach-Object { Test-Python (Join-Path $_.FullName 'python.exe') } |
            Where-Object { $_ } | Select-Object -First 1
        if ($found) { return $found }
    }
    return $null
}

function Find-DockerDesktop {
    $cmd = Get-Command docker -ErrorAction SilentlyContinue
    if ($cmd) {
        $exe = Join-Path (Split-Path (Split-Path (Split-Path $cmd.Source))) 'Docker Desktop.exe'
        if (Test-Path $exe) { return $exe }
    }
    $default = Join-Path $env:ProgramFiles 'Docker\Docker\Docker Desktop.exe'
    if (Test-Path $default) { Add-SessionPath (Join-Path $env:ProgramFiles 'Docker\Docker\resources\bin'); return $default }
    return $null
}

function Find-VisualStudio {
    $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
    if (-not (Test-Path $vswhere)) { return $null }
    $paths = & $vswhere -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
    # Prefer an installation that already has the CMake tools.
    $withCMake = $paths | Where-Object { Test-VsCMake $_ } | Select-Object -First 1
    if ($withCMake) { return $withCMake }
    return ($paths | Where-Object { Test-Path (Join-Path $_ 'VC\Auxiliary\Build\vcvars64.bat') } | Select-Object -First 1)
}

function Test-VsCMake([string]$vs) {
    $base = Join-Path $vs 'Common7\IDE\CommonExtensions\Microsoft\CMake'
    (Test-Path (Join-Path $base 'CMake\bin\cmake.exe')) -and (Test-Path (Join-Path $base 'Ninja\ninja.exe'))
}

function Resolve-QtDir([string]$dir) {
    # Accepts C:\Qt, C:\Qt\6.8.3 or C:\Qt\6.8.3\msvc2022_64.
    if (-not $dir -or -not (Test-Path $dir)) { return $null }
    if (Test-Path (Join-Path $dir 'bin\Qt6Core.dll')) { return (Resolve-Path $dir).Path }
    $kit = Join-Path $dir 'msvc2022_64'
    if (Test-Path (Join-Path $kit 'bin\Qt6Core.dll')) { return (Resolve-Path $kit).Path }
    $versions = Get-ChildItem $dir -Directory -ErrorAction SilentlyContinue | Where-Object { $_.Name -match '^6\.\d+(\.\d+)?$' } |
        Sort-Object { [version]$_.Name } -Descending
    foreach ($v in $versions) {
        $kit = Join-Path $v.FullName 'msvc2022_64'
        if (Test-Path (Join-Path $kit 'bin\Qt6Core.dll')) { return $kit }
    }
    return $null
}

function Find-Qt {
    foreach ($candidate in @($QtDir, 'C:\Qt', 'D:\Qt', "$env:USERPROFILE\Qt")) {
        $q = Resolve-QtDir $candidate
        if ($q -and (Test-Path (Join-Path $q 'bin\Qt6WebSockets.dll'))) { return $q }
    }
    return $null
}

# ---------------------------------------------------------------------------
# Where and what
# ---------------------------------------------------------------------------
Write-Host 'Net Team Session Manager - installer' -ForegroundColor White
$scriptRoot = $PSScriptRoot
$runningFromClone = $scriptRoot -and (Test-Path (Join-Path $scriptRoot 'backend\server.py'))

if (-not $InstallDir) {
    $default = Join-Path $HOME 'NetTeamSessionMgr'
    if ($runningFromClone) { $default = $scriptRoot }
    $InstallDir = Ask-Folder 'Install folder' $default
}
$InstallDir = [IO.Path]::GetFullPath($InstallDir)

if (-not $Component) {
    $c = Ask-Choice 'Install [A]ll (client and server), [C]lient only, or [S]erver only' @('A', 'C', 'S') 'A'
    $Component = @{ A = 'All'; C = 'Client'; S = 'Server' }[$c]
}
$wantServer = $Component -ne 'Client'
$wantClient = $Component -ne 'Server'
Info "folder:    $InstallDir"
Info "component: $Component   (branch $Branch of $RepoUrl)"

# ---------------------------------------------------------------------------
Step "Checking prerequisites"

$git = Find-Git
if (-not $git -and -not $NoGit -and -not $NoUpdate) {
    Resolve-Missing 'Git' 'It is optional: without it the installer downloads a ZIP snapshot (updates then re-download).' `
        "$env:ProgramFiles\Git" `
        { param($d) Install-WithWinget 'Git.Git' @('--location', $d); Add-SessionPath (Join-Path $d 'cmd') } `
        { param($d) foreach ($p in @($d, (Join-Path $d 'cmd'), (Join-Path $d 'bin'))) { if (Test-Path (Join-Path $p 'git.exe')) { Add-SessionPath $p } } } `
        'optional (winget install Git.Git)'
    $git = Find-Git
    if (-not $git) { $problems.Remove(($problems | Where-Object { $_ -like 'Git:*' } | Select-Object -First 1)) | Out-Null }
}
if ($git) { Ok (& $git --version) } elseif (-not $NoUpdate) { Warn 'no Git: a ZIP snapshot will be downloaded'; $NoGit = $true }

$python = $null
$needPython = $wantServer -or ($wantClient -and -not (Find-Qt))
if ($needPython) {
    $python = Find-Python
    if (-not $python) {
        $why = 'It runs the server.'
        if (-not $wantServer) { $why = 'It is needed to download Qt (aqtinstall).' }
        Resolve-Missing 'Python 3.11+' $why "$env:LOCALAPPDATA\Programs\Python\Python312" `
            { param($d) Install-WithWinget 'Python.Python.3.12' @('--override', "/quiet InstallAllUsers=0 PrependPath=1 Include_launcher=1 Include_test=0 TargetDir=`"$d`"") } `
            { param($d) if (Test-Python (Join-Path $d 'python.exe')) { Add-SessionPath $d } else { Warn "no Python 3.11+ in $d" } } `
            'winget install Python.Python.3.12  (or https://www.python.org/downloads/)'
        $python = Find-Python
    }
    if ($python) { Ok ("Python " + (& $python -c "import sys; print(sys.version.split()[0])") + "  $python") }
}

$dockerDesktop = $null
if ($wantServer) {
    $dockerDesktop = Find-DockerDesktop
    if (-not $dockerDesktop -or -not (Have 'docker')) {
        Resolve-Missing 'Docker Desktop' 'The database (PostgreSQL) runs in a Docker container.' "$env:ProgramFiles\Docker\Docker" `
            { param($d)
              Install-WithWinget 'Docker.DockerDesktop' @('--override', "install --quiet --accept-license --installation-dir=`"$d`"")
              Add-SessionPath (Join-Path $d 'resources\bin')
              Warn 'Docker Desktop needs WSL 2 and usually a sign-out or restart before its first start.' } `
            { param($d) if (Test-Path (Join-Path $d 'resources\bin\docker.exe')) { Add-SessionPath (Join-Path $d 'resources\bin') } else { Warn "no resources\bin\docker.exe in $d" } } `
            'winget install Docker.DockerDesktop  (https://www.docker.com/products/docker-desktop/)'
        $dockerDesktop = Find-DockerDesktop
    }
    if ($dockerDesktop -and (Have 'docker')) { Ok ((docker --version) + "  $dockerDesktop") }
    elseif (-not ($problems | Where-Object { $_ -like 'Docker*' })) { $problems.Add('Docker Desktop: not found after installing; restart Windows and run the installer again') }
}

$vsPath = $null
$qt = $null
if ($wantClient) {
    $vsPath = Find-VisualStudio
    if (-not $vsPath) {
        Resolve-Missing 'Visual Studio C++ build tools' 'They compile the desktop client.' `
            "${env:ProgramFiles(x86)}\Microsoft Visual Studio\2022\BuildTools" `
            { param($d) Install-WithWinget 'Microsoft.VisualStudio.2022.BuildTools' @('--override',
                "--quiet --wait --norestart --installPath `"$d`" --add Microsoft.VisualStudio.Workload.VCTools --add Microsoft.VisualStudio.Component.VC.CMake.Project --includeRecommended") } `
            { param($d) if (-not (Test-Path (Join-Path $d 'VC\Auxiliary\Build\vcvars64.bat'))) { Warn "no VC\Auxiliary\Build\vcvars64.bat in $d" } else { $script:vsPath = $d } } `
            'winget install Microsoft.VisualStudio.2022.BuildTools --override "--quiet --wait --add Microsoft.VisualStudio.Workload.VCTools --add Microsoft.VisualStudio.Component.VC.CMake.Project --includeRecommended"'
        if (-not $vsPath) { $vsPath = Find-VisualStudio }
    }
    if ($vsPath -and -not (Test-VsCMake $vsPath)) {
        Warn "the 'C++ CMake tools for Windows' component (CMake + Ninja) is missing in $vsPath"
        if (Ask-YesNo '        Add it with the Visual Studio Installer now?' ([bool]$InstallPrerequisites -or $interactive)) {
            $setup = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\setup.exe'
            & $setup modify --installPath $vsPath --add Microsoft.VisualStudio.Component.VC.CMake.Project --quiet --norestart | Out-Null
        }
        if (-not (Test-VsCMake $vsPath)) { $problems.Add("C++ CMake tools: Visual Studio Installer > Modify > add 'C++ CMake tools for Windows' to $vsPath") }
    }
    if ($vsPath -and (Test-VsCMake $vsPath)) { Ok "Visual Studio C++ tools: $vsPath" }

    $qt = Find-Qt
    if (-not $qt) {
        Resolve-Missing "Qt $QtVersion (MSVC 2022 64-bit + Qt WebSockets)" 'The client is built with it.' 'C:\Qt' `
            { param($d)
              if (-not $python) { $script:python = Find-Python }
              if (-not $python) { throw 'Python 3.11+ is needed to download Qt: install it first' }
              Info "downloading Qt $QtVersion into $d with aqtinstall (about 1.5 GB)..."
              Invoke-Checked 'pip install aqtinstall' { & $python -m pip install --user --upgrade --quiet aqtinstall }
              Invoke-Checked 'aqt install-qt' { & $python -m aqt install-qt windows desktop $QtVersion win64_msvc2022_64 -m qtwebsockets -O $d }
              $script:QtDir = Join-Path $d "$QtVersion\msvc2022_64" } `
            { param($d) $script:QtDir = $d } `
            "Qt Online Installer: Qt $QtVersion > MSVC 2022 64-bit + Additional Libraries > Qt WebSockets"
        $qt = Find-Qt
        if (-not $qt -and $QtDir) {
            $q = Resolve-QtDir $QtDir
            if ($q) { $problems.Add("Qt WebSockets is missing in $q (Qt Maintenance Tool: add 'Qt WebSockets')") }
        }
    }
    if ($qt) { Ok "Qt: $qt" }
}

if ($problems.Count -gt 0) {
    Write-Host "`nMissing prerequisites:" -ForegroundColor Red
    $problems | ForEach-Object { Write-Host "  - $_" }
    Write-Host "`nInstall them (or run the installer again and choose Install) and run it again."
    exit 1
}

# ---------------------------------------------------------------------------
function Get-GitHubRepo {
    if ($RepoUrl -match 'github\.com[/:]([^/]+)/([^/.]+?)(\.git)?/?$') { return @($Matches[1], $Matches[2]) }
    return $null
}

function Update-FromZip {
    $gh = Get-GitHubRepo
    if (-not $gh) { throw "a ZIP download needs a GitHub -RepoUrl (got $RepoUrl); install Git instead" }
    $owner, $repo = $gh
    $sha = ''
    try {
        $commit = Invoke-RestMethod -UseBasicParsing "https://api.github.com/repos/$owner/$repo/commits/$Branch"
        $sha = $commit.sha
        Info ("latest: {0} {1}" -f $sha.Substring(0, 7), ($commit.commit.message -split "`n")[0])
    } catch { Warn "could not read the latest commit from the GitHub API: $($_.Exception.Message)" }
    $versionFile = Join-Path $InstallDir '.netteam-version'
    if ($sha -and (Test-Path $versionFile) -and ((Get-Content $versionFile -Raw).Trim() -eq $sha)) {
        Ok 'already the latest version'
        return
    }
    $tmp = Join-Path $env:TEMP ("netteam_" + [guid]::NewGuid().ToString('N'))
    New-Item -ItemType Directory $tmp | Out-Null
    try {
        $zip = Join-Path $tmp 'src.zip'
        $ref = $Branch
        if ($sha) { $ref = $sha }
        Info "downloading https://github.com/$owner/$repo/archive/$ref.zip ..."
        Invoke-WebRequest -UseBasicParsing "https://github.com/$owner/$repo/archive/$ref.zip" -OutFile $zip
        Expand-Archive $zip -DestinationPath $tmp
        $src = Get-ChildItem $tmp -Directory | Select-Object -First 1
        New-Item -ItemType Directory -Force $InstallDir | Out-Null
        # Copy over the old files; local files (build output, .venv, config) stay.
        & robocopy $src.FullName $InstallDir /E /NFL /NDL /NJH /NJS /NP | Out-Null
        if ($LASTEXITCODE -ge 8) { throw "copying the files failed (robocopy exit code $LASTEXITCODE)" }
        if ($sha) { Set-Content -Path $versionFile -Value $sha -Encoding ASCII }
    } finally { Remove-Item $tmp -Recurse -Force -ErrorAction SilentlyContinue }
    Ok 'downloaded and unpacked'
}

function Update-FromGit {
    if (Test-Path (Join-Path $InstallDir '.git')) {
        Push-Location $InstallDir
        try {
            $dirty = git status --porcelain --untracked-files=no
            if ($dirty) {
                Warn "$InstallDir has local changes to tracked files:"
                $dirty | Select-Object -First 10 | ForEach-Object { Info $_ }
                $c = Ask-Choice '        [S]tash them and update, [K]eep the current files (no update), or [A]bort' @('S', 'K', 'A') 'A'
                if ($c -eq 'A') { throw 'aborted: commit or stash the local changes, then run the installer again' }
                if ($c -eq 'K') { Warn 'not updated (local changes kept)'; return }
                Invoke-Checked 'git stash' { git stash push -m "install.ps1 $(Get-Date -Format s)" }
                Ok 'local changes stashed (git stash list / git stash pop)'
            }
            Invoke-Checked 'git fetch' { git fetch origin $Branch }
            Invoke-Checked 'git checkout' { git checkout $Branch }
            Invoke-Checked 'git pull' { git pull --ff-only origin $Branch }
        } finally { Pop-Location }
        Ok 'updated the existing clone'
    } else {
        Invoke-Checked 'git clone' { git clone --branch $Branch $RepoUrl $InstallDir }
        Ok 'cloned'
    }
}

if (-not $NoUpdate) {
    Step "Getting the latest version ($Branch) into $InstallDir"
    $isClone = Test-Path (Join-Path $InstallDir '.git')
    $isZipInstall = Test-Path (Join-Path $InstallDir '.netteam-version')
    $nonEmpty = (Test-Path $InstallDir) -and (Get-ChildItem $InstallDir -Force | Select-Object -First 1)
    if ($nonEmpty -and -not $isClone -and -not $isZipInstall) {
        throw "$InstallDir already contains other files: choose an empty folder or an existing installation"
    }
    $installerBefore = $null
    $self = Join-Path $InstallDir 'install.ps1'
    if (Test-Path $self) { $installerBefore = (Get-FileHash $self).Hash }

    if ($isClone) {
        if (-not $git) { throw "$InstallDir is a Git clone: Git is needed to update it" }
        Update-FromGit
    } elseif ($isZipInstall -or $NoGit) {
        Update-FromZip
    } else {
        Update-FromGit
    }
    if ($isClone -or (Test-Path (Join-Path $InstallDir '.git'))) {
        Push-Location $InstallDir
        Ok ("version " + (git log -1 --format='%h %ad %s' --date=short))
        Pop-Location
    }

    # The update brought a newer installer: continue with that one.
    $runningInstalled = $scriptRoot -and ((Resolve-Path $scriptRoot).Path -eq $InstallDir)
    if ((Test-Path $self) -and $installerBefore -and ((Get-FileHash $self).Hash -ne $installerBefore) -and $runningInstalled) {
        Warn 'the installer itself was updated: continuing with the new version'
        $forward = @{}
        foreach ($k in $PSBoundParameters.Keys) { $forward[$k] = $PSBoundParameters[$k] }
        $forward['InstallDir'] = $InstallDir
        $forward['Component'] = $Component
        $forward['NoUpdate'] = $true
        & $self @forward
        exit $LASTEXITCODE
    }
}
if (-not (Test-Path (Join-Path $InstallDir 'backend\server.py'))) { throw "$InstallDir does not contain the project" }

# ---------------------------------------------------------------------------
# netteam.config.cmd: tool folders for the start scripts (merged with an older one)
function Write-Config([hashtable]$values) {
    $file = Join-Path $InstallDir 'netteam.config.cmd'
    $existing = [ordered]@{}
    if (Test-Path $file) {
        foreach ($line in Get-Content $file) {
            if ($line -match '^set "([A-Z_]+)=(.*)"$' -and $Matches[1] -ne 'PATH') { $existing[$Matches[1]] = $Matches[2] }
        }
    }
    foreach ($k in $values.Keys) { if ($values[$k]) { $existing[$k] = $values[$k] } }
    $lines = @('@echo off',
        "rem Written by install.ps1 on $(Get-Date -Format 'yyyy-MM-dd HH:mm'). Tool folders used by the",
        'rem start scripts (scripts\netteam_env.cmd). Not in git; run install.ps1 again to refresh.')
    foreach ($k in $existing.Keys) { $lines += "set `"$k=$($existing[$k])`"" }
    if ($extraPath.Count -gt 0) { $lines += "set `"PATH=$($extraPath -join ';');%PATH%`"" }
    Set-Content -Path $file -Value $lines -Encoding ASCII
}

$config = @{}
if ($dockerDesktop) { $config['DOCKER_DESKTOP'] = $dockerDesktop }
if ($qt) { $config['QT_DIR'] = $qt }
if ($vsPath) { $config['VSDIR'] = $vsPath }

# ---------------------------------------------------------------------------
$venvPython = Join-Path $InstallDir 'backend\.venv\Scripts\python.exe'
if ($wantServer) {
    Step 'Server: Python environment (backend\.venv)'
    if (-not (Test-Path $venvPython)) {
        Invoke-Checked 'python -m venv' { & $python -m venv (Join-Path $InstallDir 'backend\.venv') }
    }
    Invoke-Checked 'pip install' {
        & $venvPython -m pip install --disable-pip-version-check --quiet -r (Join-Path $InstallDir 'backend\requirements.txt')
    }
    Ok 'backend packages installed'
    $config['NETTEAM_PYTHON'] = $venvPython
    Write-Config $config

    Step 'Server: PostgreSQL database (Docker)'
    Invoke-Cmd 'starting the database' "call `"$InstallDir\scripts\netteam_env.cmd`" && call `"$InstallDir\scripts\start_db.cmd`""
    Push-Location (Join-Path $InstallDir 'backend')
    try { Invoke-Checked 'database setup' { & $venvPython db_tool.py ensure visio_graph } } finally { Pop-Location }
    Ok 'database visio_graph is ready'
    $summary.Add("Server:  $InstallDir\dbserver_start.bat   (clients connect to ws://${env:COMPUTERNAME}:8000)")
}
Write-Config $config

if ($wantClient) {
    Step "Client: building the application (Release) with Qt $qt"
    Invoke-Cmd 'build' "`"$InstallDir\frontend\build.bat`" Release app"
    $exe = Join-Path $InstallDir 'frontend\build\app\visio_designer.exe'
    if (-not (Test-Path $exe)) { throw "the build did not produce $exe" }
    Ok "built $exe"
    $summary.Add("Client:  $InstallDir\client_start.bat")
}

# ---------------------------------------------------------------------------
if (-not $NoSelfTest) {
    Step 'Self-test'
    if ($wantServer) {
        $listener = [System.Net.Sockets.TcpListener]::new([Net.IPAddress]::Loopback, 0)
        $listener.Start(); $port = $listener.LocalEndpoint.Port; $listener.Stop()
        $env:DATABASE_URL = 'postgresql://visio_user:visio_password@localhost:5432/visio_graph'
        $server = Start-Process -FilePath $venvPython -ArgumentList @('-m', 'uvicorn', 'server:app', '--port', "$port") `
            -WorkingDirectory (Join-Path $InstallDir 'backend') -WindowStyle Hidden -PassThru
        $healthy = $false
        try {
            for ($i = 0; $i -lt 40 -and -not $server.HasExited; $i++) {
                Start-Sleep -Milliseconds 500
                try {
                    $r = Invoke-RestMethod -UseBasicParsing "http://127.0.0.1:$port/health" -TimeoutSec 2
                    if ($r.status -eq 'ok') { $healthy = $true; break }
                } catch { }
            }
        } finally {
            if (-not $server.HasExited) { Stop-Process -Id $server.Id -Force -ErrorAction SilentlyContinue }
            Remove-Item Env:DATABASE_URL -ErrorAction SilentlyContinue
        }
        if ($healthy) { Ok 'the server starts and answers /health' }
        else { throw 'the server did not start: run dbserver_start.bat to see the error' }
    }
    if ($wantClient) {
        $exe = Join-Path $InstallDir 'frontend\build\app\visio_designer.exe'
        # --self-test creates the QApplication (loads Qt + the platform plugin) and exits.
        $p = Start-Process -FilePath $exe -ArgumentList '--self-test' -PassThru
        if (-not $p.WaitForExit(30000)) { Stop-Process -Id $p.Id -Force; throw 'the client did not exit after --self-test' }
        if ($p.ExitCode -ne 0) { throw ("the client failed to start (exit code 0x{0:X8}): missing Qt or VC++ runtime DLLs?" -f $p.ExitCode) }
        Ok 'the client starts (Qt runtime found)'
    }
}

# ---------------------------------------------------------------------------
if ($wantServer -and $interactive) {
    $rule = Get-NetFirewallRule -DisplayName 'Network Designer server (TCP 8000)' -ErrorAction SilentlyContinue
    if (-not $rule -and (Ask-YesNo 'Allow team members on other PCs to connect to this server (Windows Firewall rule for TCP 8000, needs administrator)?' $false)) {
        Start-Process powershell -Verb RunAs -Wait -ArgumentList @('-NoProfile', '-Command',
            "New-NetFirewallRule -DisplayName 'Network Designer server (TCP 8000)' -Direction Inbound -Protocol TCP -LocalPort 8000 -Action Allow -Profile Domain,Private | Out-Null")
        Ok 'firewall rule added'
    }
}

if (-not $NoShortcuts -and (Ask-YesNo 'Create desktop shortcuts?' $true)) {
    Step 'Desktop shortcuts'
    $shell = New-Object -ComObject WScript.Shell
    $desktopDir = [Environment]::GetFolderPath('Desktop')
    $links = @()
    # Icons come from the repository (frontend\resources\icons), so a server-only
    # install (no client build) gets its icon too.
    if ($wantClient) { $links += , @('Network Designer', 'client_start.bat', 'app.ico') }
    if ($wantServer) { $links += , @('Network Designer Server', 'dbserver_start.bat', 'server.ico') }
    foreach ($l in $links) {
        $lnk = $shell.CreateShortcut((Join-Path $desktopDir ($l[0] + '.lnk')))
        $lnk.TargetPath = Join-Path $InstallDir $l[1]
        $lnk.WorkingDirectory = $InstallDir
        $icon = Join-Path $InstallDir ('frontend\resources\icons\' + $l[2])
        if (Test-Path $icon) { $lnk.IconLocation = "$icon,0" }
        $lnk.Save()
        Ok ("Desktop\" + $l[0])
    }
}

Step 'Done'
$summary | ForEach-Object { Write-Host "  $_" }
Write-Host "  Tool folders: $InstallDir\netteam.config.cmd"
Write-Host "  User manual:  $InstallDir\docs\USER_MANUAL.md  (F1 in the app)"
Write-Host '  Run the installer again at any time to update to the latest version.'
