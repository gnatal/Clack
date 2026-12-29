# Installs each Windows release artifact, checks it and uninstalls it again.
# Meant for a clean machine without MSYS2 on PATH, so that a DLL missing from
# the package cannot be found elsewhere:
#
#   powershell -File tools\package\verify-windows.ps1 -Dist dist -Version 0.1.0
param(
    [Parameter(Mandatory = $true)][string]$Dist,
    [Parameter(Mandatory = $true)][string]$Version,
    [switch]$RequireSignature
)
$ErrorActionPreference = 'Stop'
$env:PATH = "$env:SystemRoot\System32;$env:SystemRoot"
$base = Join-Path (Resolve-Path $Dist) "Clack-$Version-windows-x86_64"
$installDir = Join-Path $env:LOCALAPPDATA 'Programs\Clack'
$urlKey = 'HKCU:\Software\Classes\clack\shell\open\command'
$toastKey = 'HKCU:\Software\Classes\AppUserModelId\Clack.Client'
$work = Join-Path ([IO.Path]::GetTempPath()) "clack-verify-$PID"
New-Item -ItemType Directory $work | Out-Null

function Invoke-Checked([string]$File, [string[]]$Arguments, [string]$What) {
    $p = Start-Process -FilePath $File -ArgumentList $Arguments -PassThru -NoNewWindow `
        -RedirectStandardOutput "$work\out.txt" -RedirectStandardError "$work\err.txt"
    $null = $p.Handle  # Without this ExitCode stays empty.
    if (-not $p.WaitForExit(120000)) {
        $p.Kill()
        throw "$What did not finish"
    }
    Get-Content "$work\out.txt"
    if ($p.ExitCode -ne 0) {
        Get-Content "$work\err.txt"
        throw "$What failed with exit code $($p.ExitCode)"
    }
}

function Test-App([string]$Dir) {
    if (-not (Test-Path "$Dir\clack.png")) { throw 'the notification icon is missing' }
    Invoke-Checked "$Dir\clack.exe" @('--self-check') 'self-check'
    Invoke-Checked "$Dir\clack_server.exe" @('--version') 'server version'
    $shot = "$work\shot.bmp"
    Remove-Item $shot -ErrorAction SilentlyContinue
    $env:SDL_RENDER_DRIVER = 'software'
    Invoke-Checked "$Dir\clack.exe" @('--no-keychain', '--data-dir', "`"$work\data`"", '--screenshot', "`"$shot`"") 'first launch'
    if (-not (Test-Path $shot)) { throw 'first launch drew nothing' }
}

function Test-Signature([string]$File) {
    $status = (Get-AuthenticodeSignature $File).Status
    Write-Host "signature of $(Split-Path -Leaf $File): $status"
    if ($RequireSignature -and $status -ne 'Valid') { throw "$File is not signed" }
}

function Test-UrlScheme() {
    $command = (Get-ItemProperty $urlKey).'(default)'
    if ($command -ne "`"$installDir\clack.exe`" --url-handler `"%1`"") { throw "clack:// opens $command" }
}

function Test-Removed() {
    if (Test-Path "$installDir\clack.exe") { throw 'uninstall left clack.exe behind' }
    if (Test-Path $urlKey) { throw 'uninstall left the clack:// key behind' }
    if (Test-Path $toastKey) { throw 'uninstall left the notification key behind' }
}

try {
    Write-Host '== portable zip'
    Expand-Archive "$base.zip" "$work\zip"
    Test-App "$work\zip\Clack"

    Write-Host '== setup.exe'
    Test-Signature "$base-setup.exe"
    Invoke-Checked "$base-setup.exe" @('/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART') 'setup'
    Test-App $installDir
    Test-UrlScheme
    Invoke-Checked "$installDir\unins000.exe" @('/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART') 'setup uninstall'
    Start-Sleep -Seconds 3  # The uninstaller finishes from a copy of itself.
    Test-Removed

    Write-Host '== msi'
    Test-Signature "$base.msi"
    Invoke-Checked 'msiexec.exe' @('/i', "`"$base.msi`"", '/qn', '/norestart') 'msi install'
    Test-App $installDir
    Test-UrlScheme
    Invoke-Checked 'msiexec.exe' @('/x', "`"$base.msi`"", '/qn', '/norestart') 'msi uninstall'
    Test-Removed
    Write-Host 'verify: Windows artifacts ok'
} finally {
    Remove-Item -Recurse -Force $work -ErrorAction SilentlyContinue
}
