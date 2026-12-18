# Builds one of the games in one go from the source, as the APB recomp's
# build-apb.ps1: configures (the first time), lifts your disc's main.dol and
# builds the game's program. Run it again after a `git pull`: only what changed
# is rebuilt.
#
#   powershell -ExecutionPolicy Bypass -File tools\build-fit.ps1 -Game <wiifit|wiifitplus> [-Disc <folder>] [-Run] [-Pull] [-ChooseDisc]
#   powershell -ExecutionPolicy Bypass -File tools\build-fit.ps1 -All [-Pull]
#
# On Windows, "Play Wii Fit.bat", "Play Wii Fit Plus.bat" and "Update.bat" in
# the project's folder run it for you:
# double-click them. It needs Visual Studio 2022 17.10 or newer (with "Desktop
# development with C++") and finds its CMake and Git itself, from any window.
# Each game remembers its own disc (build-game\disc-<game>.txt); with no -Disc
# it uses that, else asks with a folder picker. -Run starts the game after;
# -Pull fetches the latest code first; -Play starts it straight away if it's
# already built. -All rebuilds every game whose disc is remembered, without
# starting any (Update.bat).
param(
    [ValidateSet("wiifit", "wiifitplus")]
    [string]$Game = "wiifit",
    [string]$Disc = "",
    [switch]$Run,
    [switch]$Pull,
    [switch]$ChooseDisc,
    [switch]$Play,     # start the game if it's built (the Play .bat files); else build it, then start it
    [switch]$All       # rebuild every game whose disc is remembered (Update.bat)
)
$ErrorActionPreference = "Stop"
trap {   # any failure: say what in one red line, and end with an error code
    Write-Host ""
    Write-Host "Stopped: $_" -ForegroundColor Red
    exit 1
}
$root = Split-Path -Parent $PSScriptRoot
$build = Join-Path $root "build-game"
$onWindows = ($PSVersionTable.PSEdition -eq "Desktop") -or $IsWindows   # Windows PowerShell 5.1 has no $IsWindows

# The games: title, disc ID and revision, the CMake variable naming its main.dol.
$games = [ordered]@{
    "wiifit"     = @{ Title = "Wii Fit"; Id = "RFNE01"; Revision = 1; Variable = "QILIN_FIT_DOL" }
    "wiifitplus" = @{ Title = "Wii Fit Plus"; Id = "RFPE01"; Revision = 0; Variable = "QILIN_FIT_PLUS_DOL" }
}
function Get-DiscFile([string]$name) { Join-Path $build "disc-$name.txt" }
# Paths are taken literally (-LiteralPath): a folder named "Wii Fit [RFNE01]" isn't a wildcard.
function Test-Disc([string]$folder) {
    $folder -and (Test-Path -LiteralPath (Join-Path $folder "sys/main.dol") -PathType Leaf) -and
        (Test-Path -LiteralPath (Join-Path $folder "sys/fst.bin") -PathType Leaf) -and (Test-Path -LiteralPath (Join-Path $folder "files") -PathType Container)
}
# One argument for Start-Process, quoted so the program gets it whole: a trailing backslash (a
# drive's root, "E:\") is doubled, or it would escape the closing quote.
function Format-Argument([string]$value) { '"' + ($value -replace '(\\+)$', '$1$1') + '"' }
$exeSuffix = if ($onWindows) { ".exe" } else { "" }
function Find-Program([string]$name) {
    @((Join-Path $build "Release/$name$exeSuffix"), (Join-Path $build "$name$exeSuffix")) | Where-Object { Test-Path -LiteralPath $_ -PathType Leaf } | Select-Object -First 1
}

$title = $games[$Game].Title
$discFile = Get-DiscFile $Game
if ($Play -and -not $All -and -not $Disc -and -not $ChooseDisc -and -not $Pull) {
    $built = Find-Program $Game
    if ($built -and (Test-Path -LiteralPath $discFile -PathType Leaf)) {
        $last = (Get-Content -LiteralPath $discFile -Raw).Trim()
        if (Test-Disc $last) {
            Start-Process -FilePath $built -ArgumentList (Format-Argument $last) -WorkingDirectory (Split-Path -Parent $built)
            exit 0
        }
        # The disc was moved or deleted: ask for it again (below) rather than stop, and build
        # against the folder chosen (only what changed is rebuilt).
        Write-Host "The disc $title was built from ($last) is incomplete or has moved: choose it again." -ForegroundColor Yellow
        $ChooseDisc = $true
    } else {
        Write-Host "$title isn't built yet: building it now. The first build takes 10 to 40 minutes."
    }
    $Run = $true
}

if ($Play) { $Run = $true }

function Invoke-Step([string]$what, [string]$exe, [string[]]$arguments) {
    Write-Host "== $what" -ForegroundColor Cyan
    & $exe @arguments
    if ($LASTEXITCODE -ne 0) { throw "$what failed (exit code $LASTEXITCODE)" }
}

# CMake and Git: on the PATH, else the ones Visual Studio installs, else the usual places.
function Add-Tool([string]$name, [string[]]$folders) {
    if (Get-Command $name -ErrorAction SilentlyContinue) { return $true }
    foreach ($f in $folders) {
        if ($f -and (Test-Path (Join-Path $f "$name.exe"))) {
            $env:PATH = "$f;$env:PATH"
            return $true
        }
    }
    return $false
}
if ($onWindows) {
    $vs = ""
    $vswhere = Join-Path ${env:ProgramFiles(x86)} "Microsoft Visual Studio\Installer\vswhere.exe"
    # One with the C++ tools, 17.10 or newer (Build Tools alone, or an install without C++, isn't enough).
    $vsVersion = ""
    if (Test-Path $vswhere) {
        $found = (& $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -version "[17.10," -format json) -join "`n" | ConvertFrom-Json
        if ($found) { $vs = @($found)[0].installationPath; $vsVersion = [string]@($found)[0].installationVersion }
    }
    $ide = if ($vs) { Join-Path $vs "Common7\IDE\CommonExtensions\Microsoft" } else { "" }
    $haveCmake = Add-Tool "cmake" @($(if ($ide) { Join-Path $ide "CMake\CMake\bin" }), (Join-Path $env:ProgramFiles "CMake\bin"))
    $haveGit = Add-Tool "git" @((Join-Path $env:ProgramFiles "Git\cmd"), $(if ($ide) { Join-Path $ide "TeamFoundation\Team Explorer\Git\cmd" }))
    if (-not $vs) { throw "Visual Studio 2022 (17.10 or newer) or 2026 with C++ wasn't found. Install it (the free Community edition) with 'Desktop development with C++'." }
    if (-not $haveCmake) { throw "CMake wasn't found. In the Visual Studio Installer, add 'C++ CMake tools for Windows'." }
    if (-not $haveGit) { throw "Git wasn't found. Install Git for Windows (git-scm.com), or add 'Git for Windows' in the Visual Studio Installer." }
} elseif (-not (Get-Command cmake -ErrorAction SilentlyContinue)) {
    throw "CMake isn't installed."
}

if ($Pull) {
    Write-Host "== Getting the latest code" -ForegroundColor Cyan
    & git -C $root rev-parse --git-dir 2>$null | Out-Null
    if ($LASTEXITCODE -ne 0) { throw "this folder isn't a git clone (a downloaded source zip?), so it can't update itself: download the new source, or clone it with git" }
    & git -C $root pull --ff-only
    if ($LASTEXITCODE -ne 0) { throw "git pull failed (exit code $LASTEXITCODE). If you changed files in the project folder, that's why." }
}

# The games to build, each with its extracted disc: the one used last, else ask.
$discs = [ordered]@{}
if ($All) {
    foreach ($name in $games.Keys) {
        $file = Get-DiscFile $name
        if (Test-Path -LiteralPath $file -PathType Leaf) {
            $last = (Get-Content -LiteralPath $file -Raw).Trim()
            if (Test-Disc $last) { $discs[$name] = $last }
            else { Write-Host "$($games[$name].Title): the remembered disc $last is incomplete or moved: skipped." -ForegroundColor Yellow }
        }
    }
    if ($discs.Count -eq 0) { throw "no game has been built here yet: double-click one of the Play .bat files first" }
} else {
    if (-not $Disc -and -not $ChooseDisc -and (Test-Path -LiteralPath $discFile)) { $Disc = (Get-Content -LiteralPath $discFile -Raw).Trim() }
    while (-not (Test-Disc $Disc)) {
        if ($Disc) {
            if ((Split-Path -Leaf $Disc) -eq "sys" -and (Test-Path -LiteralPath (Join-Path $Disc "main.dol"))) { $Disc = Split-Path -Parent $Disc; continue }
            # The folder Dolphin's Extract Entire Disc was given holds the disc's partitions: DATA is the game's.
            if (Test-Disc (Join-Path $Disc "DATA")) { $Disc = Join-Path $Disc "DATA"; continue }
            Write-Host "$Disc is incomplete: choose the folder Dolphin's Extract Entire Disc made (it holds sys/main.dol, sys/fst.bin and files)." -ForegroundColor Yellow
        }
        if (-not $onWindows) { throw "give the extracted disc with -Disc <folder>" }
        Add-Type -AssemblyName System.Windows.Forms
        $dialog = New-Object System.Windows.Forms.FolderBrowserDialog
        $dialog.Description = "Choose your extracted $title disc (USA, $($games[$Game].Id), revision $($games[$Game].Revision)): the folder that holds sys and files (Dolphin: Extract Entire Disc)"
        $dialog.ShowNewFolderButton = $false
        if ($dialog.ShowDialog() -ne [System.Windows.Forms.DialogResult]::OK) { throw "no disc folder chosen" }
        $Disc = $dialog.SelectedPath
    }
    $discs[$Game] = (Resolve-Path -LiteralPath $Disc).Path
}

# Built for this PC's own processor (QILIN_NATIVE: AVX2 and FMA where it has them).
$configure = @("-S", $root, "-B", $build, "-DQILIN_NATIVE=ON")
foreach ($name in $discs.Keys) { $configure += "-D$($games[$name].Variable)=$(Join-Path $discs[$name] 'sys\main.dol')" }
if ($onWindows -and -not (Test-Path -LiteralPath (Join-Path $build "CMakeCache.txt"))) {
    # The generator of the Visual Studio found (2026 only: the 2022 generator can't find it).
    $generator = if ($vsVersion.StartsWith("18.")) { "Visual Studio 18 2026" } else { "Visual Studio 17 2022" }
    $configure += @("-G", $generator, "-A", "x64")
}
# One build at a time in the build folder: two Play .bat files double-clicked together ran two configures
# and two MSBuilds over the same files. The lock goes with this process.
New-Item -ItemType Directory -Force -Path $build | Out-Null
try { $buildLock = [IO.File]::Open((Join-Path $build ".build-lock"), 'OpenOrCreate', 'ReadWrite', 'None') }
catch { throw "another build is running in this folder (another Play or Update window): let it finish, then try again" }
if (-not $onWindows) { $configure += "-DCMAKE_BUILD_TYPE=Release" }
Invoke-Step "Configuring" "cmake" $configure
foreach ($name in $discs.Keys) {
    $t = $games[$name].Title
    Invoke-Step "Building $t (the first time lifts and compiles the whole game: 10 to 40 minutes)" "cmake" @("--build", $build, "--config", "Release", "--target", $name, "--parallel")
    $program = Find-Program $name
    if (-not $program) { throw "built, but $name$exeSuffix isn't where it should be" }
    # Commit the selection only after both compilation and finding the output succeed.
    $file = Get-DiscFile $name
    Set-Content -LiteralPath "$file.tmp" -Value $discs[$name] -Encoding UTF8
    Move-Item -LiteralPath "$file.tmp" -Destination $file -Force
    Write-Host "Built: $program" -ForegroundColor Green
    if ($Run -and -not $All) {
        Write-Host "Starting $t..."
        Start-Process -FilePath $program -ArgumentList (Format-Argument $discs[$name]) -WorkingDirectory (Split-Path -Parent $program)
    } else {
        Write-Host "Run it with:  & `"$program`" $(Format-Argument $discs[$name])"
    }
}
