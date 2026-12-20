<#
.SYNOPSIS
    Publish this PC's Windows build of the sim to GitHub Releases: tools/publish_build.sh, from PowerShell.

.DESCRIPTION
    The same script and arguments as from Git Bash (see tools/publish_build.sh for what each does):

        tools\publish_build.ps1 latest            # this commit's zip on the rolling latest-dev pre-release
        tools\publish_build.ps1 stable            # adds the Windows zip to release v<ProjectVersion>
        tools\publish_build.ps1 latest -check     # every check, and what it would publish; builds nothing

    It runs publish_build.sh with Git for Windows' bash. Plain `bash` from PowerShell is usually WSL's
    (C:\Windows\System32\bash.exe), which can't run the Windows build.
#>
$ErrorActionPreference = "Stop"

function Find-GitBash {
    # Git for Windows: <root>\bin\bash.exe, where `git --exec-path` is <root>\mingw64\libexec\git-core
    $git = Get-Command git -ErrorAction SilentlyContinue
    if ($git) {
        $exec = (& git --exec-path 2>$null)
        if ($exec) {
            $root = Split-Path (Split-Path (Split-Path $exec -Parent) -Parent) -Parent
            $bash = Join-Path $root "bin\bash.exe"
            if (Test-Path $bash) { return $bash }
        }
    }
    foreach ($root in @("$env:ProgramFiles\Git", "${env:ProgramFiles(x86)}\Git", "$env:LOCALAPPDATA\Programs\Git")) {
        $bash = Join-Path $root "bin\bash.exe"
        if (Test-Path $bash) { return $bash }
    }
    return $null
}

$bash = Find-GitBash
if (-not $bash) {
    Write-Host "ERROR: Git for Windows isn't installed (its bash runs the build): winget install Git.Git, then open a new PowerShell." -ForegroundColor Red
    exit 1
}
# -check, --check and check all mean the script's --check (and the same for the other options)
$rest = @($args | ForEach-Object { if ("$_" -match '^-{1,2}(skip-build|first|check)$') { "--$($Matches[1])" } else { "$_" } })
$script = Join-Path $PSScriptRoot "publish_build.sh"
& $bash $script @rest
exit $LASTEXITCODE
