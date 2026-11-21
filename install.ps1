<#
.SYNOPSIS
    Installs the Net Team Session Manager (Network Designer) from GitHub on Windows.

.DESCRIPTION
    1. Checks the prerequisites (Git, Python 3.11+, Docker Desktop, Visual Studio 2022
       C++ build tools, Qt 6 for MSVC 2022 64-bit with Qt WebSockets) and, with
       -InstallPrerequisites, installs the missing ones (winget; Qt via aqtinstall).
    2. Clones the repository (or updates an existing clone) into -InstallDir.
    3. Server part: installs the Python packages, starts PostgreSQL in Docker and
       brings the database schema up to date.
    4. Client part: builds the desktop application (Release) and copies the Qt runtime
       next to it.
    5. Creates desktop shortcuts "Network Designer" and "Network Designer Server".

    Run it again at any time to update an installation to the latest version.

.EXAMPLE
    powershell -ExecutionPolicy Bypass -File install.ps1
.EXAMPLE
    .\install.ps1 -InstallDir D:\Tools\NetTeam -Branch main -Component Client
.EXAMPLE
    .\install.ps1 -InstallPrerequisites      # also installs Git, Python, Docker, VS Build Tools, Qt
#>
[CmdletBinding()]
param(
    [string]$InstallDir = (Join-Path $HOME 'NetTeamSessionMgr'),
    [string]$RepoUrl = 'https://github.com/iosefgur/NetTeamSessionMgr.git',
    [string]$Branch = 'main',
    [ValidateSet('All', 'Client', 'Server')]
    [string]$Component = 'All',
    [string]$QtDir = $env:QT_DIR,
    [string]$QtVersion = '6.8.3',
    [switch]$InstallPrerequisites,
    [switch]$NoShortcuts
)

$ErrorActionPreference = 'Stop'
$wantServer = $Component -ne 'Client'
$wantClient = $Component -ne 'Server'
$problems = New-Object System.Collections.Generic.List[string]

function Step([string]$text) { Write-Host "`n==> $text" -ForegroundColor Cyan }
function Ok([string]$text) { Write-Host "    OK  $text" -ForegroundColor Green }
function Warn([string]$text) { Write-Host "    !!  $text" -ForegroundColor Yellow }
function Have([string]$exe) { [bool](Get-Command $exe -ErrorAction SilentlyContinue) }

function Invoke-Checked([string]$what, [scriptblock]$block) {
    & $block
    if ($LASTEXITCODE -ne 0) { throw "$what failed (exit code $LASTEXITCODE)" }
}

function Update-SessionPath {
    $machine = [Environment]::GetEnvironmentVariable('Path', 'Machine')
    $user = [Environment]::GetEnvironmentVariable('Path', 'User')
    $env:Path = "$machine;$user"
}

function Install-WithWinget([string]$id, [string]$extra = '') {
    if (-not (Have 'winget')) { throw "winget is not available: install '$id' manually" }
    Write-Host "    installing $id with winget..."
    $wingetArgs = @('install', '--id', $id, '-e', '--accept-package-agreements', '--accept-source-agreements')
    if ($extra) { $wingetArgs += @('--override', $extra) }
    & winget @wingetArgs
    Update-SessionPath
}

function Find-VisualStudio {
    $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
    if (-not (Test-Path $vswhere)) { return $null }
    $path = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
    if ($path -and (Test-Path (Join-Path $path 'VC\Auxiliary\Build\vcvars64.bat'))) { return $path }
    return $null
}

function Find-Qt {
    if ($QtDir -and (Test-Path (Join-Path $QtDir 'bin\Qt6Core.dll'))) { return $QtDir }
    $candidates = Get-ChildItem 'C:\Qt' -Directory -ErrorAction SilentlyContinue |
        Where-Object { $_.Name -match '^6\.\d+(\.\d+)?$' } |
        Sort-Object { [version]$_.Name } -Descending |
        ForEach-Object { Join-Path $_.FullName 'msvc2022_64' } |
        Where-Object { Test-Path (Join-Path $_ 'bin\Qt6Core.dll') }
    return ($candidates | Select-Object -First 1)
}

function Test-QtWebSockets([string]$dir) { Test-Path (Join-Path $dir 'bin\Qt6WebSockets.dll') }

# ---------------------------------------------------------------------------
Step "Checking prerequisites ($Component)"

if (-not (Have 'git')) {
    if ($InstallPrerequisites) { Install-WithWinget 'Git.Git' } else { $problems.Add('Git: winget install Git.Git') }
}
if (Have 'git') { Ok (git --version) }

$python = $null
if ($wantServer) {
    foreach ($candidate in @('python', 'py')) {
        if (Have $candidate) {
            $ver = & $candidate -c "import sys; print('%d.%d' % sys.version_info[:2])" 2>$null
            if ($ver -and [version]$ver -ge [version]'3.11') { $python = $candidate; break }
        }
    }
    if (-not $python -and $InstallPrerequisites) {
        Install-WithWinget 'Python.Python.3.12'
        if (Have 'python') { $python = 'python' }
    }
    if ($python) { Ok ("Python " + (& $python --version 2>&1)) }
    else { $problems.Add('Python 3.11 or newer: winget install Python.Python.3.12') }

    if (-not (Have 'docker')) {
        if ($InstallPrerequisites) {
            Install-WithWinget 'Docker.DockerDesktop'
            Warn 'Docker Desktop was installed: sign out/in (or reboot) once, start Docker Desktop, then run this script again.'
        }
        $problems.Add('Docker Desktop: winget install Docker.DockerDesktop')
    } else { Ok (docker --version) }
}

$vsPath = $null
$qt = $null
if ($wantClient) {
    $vsPath = Find-VisualStudio
    if (-not $vsPath -and $InstallPrerequisites) {
        Install-WithWinget 'Microsoft.VisualStudio.2022.BuildTools' `
            '--quiet --wait --norestart --add Microsoft.VisualStudio.Workload.VCTools --includeRecommended'
        $vsPath = Find-VisualStudio
    }
    if ($vsPath) { Ok "Visual Studio C++ tools: $vsPath" }
    else {
        $problems.Add('Visual Studio 2022 C++ build tools: winget install Microsoft.VisualStudio.2022.BuildTools ' +
            '--override "--quiet --wait --add Microsoft.VisualStudio.Workload.VCTools --includeRecommended"')
    }

    $qt = Find-Qt
    if ((-not $qt -or -not (Test-QtWebSockets $qt)) -and $InstallPrerequisites) {
        if (-not (Have 'python')) { throw 'Python is needed to install Qt (aqtinstall): install it first' }
        Write-Host "    installing Qt $QtVersion (msvc2022_64 + Qt WebSockets) into C:\Qt with aqtinstall..."
        Invoke-Checked 'pip install aqtinstall' { python -m pip install --user --upgrade aqtinstall }
        Invoke-Checked 'aqt install-qt' {
            python -m aqt install-qt windows desktop $QtVersion win64_msvc2022_64 -m qtwebsockets -O C:\Qt
        }
        $QtDir = "C:\Qt\$QtVersion\msvc2022_64"
        $qt = Find-Qt
    }
    if ($qt -and (Test-QtWebSockets $qt)) { Ok "Qt: $qt" }
    elseif ($qt) { $problems.Add("Qt WebSockets is missing in $qt (Qt Maintenance Tool: add 'Qt WebSockets')") }
    else {
        $problems.Add("Qt $QtVersion for MSVC 2022 64-bit with Qt WebSockets (Qt Online Installer, or run this script " +
            'with -InstallPrerequisites; or pass -QtDir C:\Qt\<version>\msvc2022_64)')
    }
}

if ($problems.Count -gt 0) {
    Write-Host "`nMissing prerequisites:" -ForegroundColor Red
    $problems | ForEach-Object { Write-Host "  - $_" }
    Write-Host "`nInstall them (or re-run with -InstallPrerequisites) and run this script again."
    exit 1
}

# ---------------------------------------------------------------------------
Step "Getting the source code ($Branch) into $InstallDir"
if (Test-Path (Join-Path $InstallDir '.git')) {
    Push-Location $InstallDir
    try {
        $dirty = git status --porcelain --untracked-files=no
        if ($dirty) { throw "$InstallDir has local changes; commit or stash them before updating" }
        Invoke-Checked 'git fetch' { git fetch origin $Branch }
        Invoke-Checked 'git checkout' { git checkout $Branch }
        Invoke-Checked 'git pull' { git pull --ff-only origin $Branch }
    } finally { Pop-Location }
    Ok 'updated the existing clone'
} elseif ((Test-Path $InstallDir) -and (Get-ChildItem $InstallDir -Force | Select-Object -First 1)) {
    throw "$InstallDir exists and is not a clone of the repository: choose another -InstallDir"
} else {
    Invoke-Checked 'git clone' { git clone --branch $Branch $RepoUrl $InstallDir }
    Ok 'cloned'
}
Push-Location $InstallDir
Ok ("version " + (git log -1 --format='%h %s'))
Pop-Location

# ---------------------------------------------------------------------------
if ($wantServer) {
    Step 'Server: Python packages'
    Invoke-Checked 'pip install' { & $python -m pip install --user -r (Join-Path $InstallDir 'backend\requirements.txt') }
    Ok 'installed backend\requirements.txt'

    Step 'Server: PostgreSQL database (Docker)'
    docker info *> $null
    if ($LASTEXITCODE -ne 0) {
        $desktop = Join-Path $env:ProgramFiles 'Docker\Docker\Docker Desktop.exe'
        if (Test-Path $desktop) {
            Write-Host '    starting Docker Desktop...'
            Start-Process $desktop
            for ($i = 0; $i -lt 60; $i++) {
                Start-Sleep -Seconds 3
                docker info *> $null
                if ($LASTEXITCODE -eq 0) { break }
            }
        }
        docker info *> $null
        if ($LASTEXITCODE -ne 0) { throw 'Docker is not running: start Docker Desktop and run this script again' }
    }
    # A database container from another clone (or an older install) is reused as it
    # is: re-creating it from this folder would only move its migrations mount here.
    $owner = $null
    $labels = docker inspect -f '{{json .Config.Labels}}' visio_graph_db 2>$null
    if ($LASTEXITCODE -eq 0 -and $labels) {
        $owner = ($labels | ConvertFrom-Json).'com.docker.compose.project.working_dir'
    }
    if ($owner -and ((Resolve-Path $owner -ErrorAction SilentlyContinue).Path -ne (Resolve-Path $InstallDir).Path)) {
        Warn "reusing the existing database container (created from $owner)"
        Invoke-Checked 'docker start' { docker start visio_graph_db | Out-Null }
    } else {
        Invoke-Checked 'docker compose up' { docker compose -f (Join-Path $InstallDir 'docker-compose.yml') up -d db }
    }
    $healthy = $false
    for ($i = 0; $i -lt 60; $i++) {
        $state = docker inspect -f '{{.State.Health.Status}}' visio_graph_db 2>$null
        if ($state -eq 'healthy') { $healthy = $true; break }
        Start-Sleep -Seconds 2
    }
    if (-not $healthy) { throw 'the database did not become healthy (docker compose logs db)' }
    Ok 'PostgreSQL is running (container visio_graph_db, port 5432)'
    Push-Location (Join-Path $InstallDir 'backend')
    try { Invoke-Checked 'database migration' { & $python db_tool.py migrate visio_graph } } finally { Pop-Location }
    Ok 'database visio_graph is up to date'
}

# ---------------------------------------------------------------------------
if ($wantClient) {
    Step "Client: building the application with Qt $qt"
    $build = Join-Path $InstallDir 'frontend\build'
    $script = @"
@echo off
set "PATH=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer;%PATH%"
call "$vsPath\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
set "PATH=$qt\bin;%PATH%"
cmake -G Ninja -B "$build" -S "$InstallDir\frontend" -DCMAKE_BUILD_TYPE=Release -DVISIO_BUILD_TESTS=OFF -DCMAKE_PREFIX_PATH="$qt" || exit /b 1
cmake --build "$build" --target visio_designer || exit /b 1
"@
    $tmp = Join-Path $env:TEMP 'netteam_build.cmd'
    Set-Content -Path $tmp -Value $script -Encoding ASCII
    try { Invoke-Checked 'build' { cmd /c "`"$tmp`"" } } finally { Remove-Item $tmp -ErrorAction SilentlyContinue }
    $exe = Join-Path $build 'app\visio_designer.exe'
    if (-not (Test-Path $exe)) { throw "the build did not produce $exe" }
    Ok "built $exe"
}

# ---------------------------------------------------------------------------
if (-not $NoShortcuts) {
    Step 'Desktop shortcuts'
    $shell = New-Object -ComObject WScript.Shell
    $desktopDir = [Environment]::GetFolderPath('Desktop')
    $links = @()
    if ($wantClient) { $links += , @('Network Designer', 'client_start.bat') }
    if ($wantServer) { $links += , @('Network Designer Server', 'dbserver_start.bat') }
    foreach ($l in $links) {
        $lnk = $shell.CreateShortcut((Join-Path $desktopDir ($l[0] + '.lnk')))
        $lnk.TargetPath = Join-Path $InstallDir $l[1]
        $lnk.WorkingDirectory = $InstallDir
        if ($wantClient -and (Test-Path (Join-Path $InstallDir 'frontend\build\app\visio_designer.exe'))) {
            $lnk.IconLocation = (Join-Path $InstallDir 'frontend\build\app\visio_designer.exe') + ',0'
        }
        $lnk.Save()
        Ok ("Desktop\" + $l[0])
    }
}

Step 'Done'
if ($wantServer) { Write-Host "  Start the server:  $InstallDir\dbserver_start.bat        (ws://localhost:8000)" }
if ($wantClient) { Write-Host "  Start the client:  $InstallDir\client_start.bat" }
Write-Host '  User manual:       docs\USER_MANUAL.md'
