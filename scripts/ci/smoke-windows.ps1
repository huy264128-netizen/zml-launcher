# Exercise the shipped executable and the native updater without an account or game.
param(
    [Parameter(Mandatory)][string]$Archive,
    [Parameter(Mandatory)][string]$Version
)
$ErrorActionPreference = 'Stop'
$dest = Join-Path $env:RUNNER_TEMP 'zml-smoke'
Expand-Archive -LiteralPath $Archive -DestinationPath $dest
$dir = Join-Path $dest 'zml-windows-x64'
$exe = Join-Path $dir 'zml.exe'
$expected = (Get-Content -Raw -LiteralPath (Join-Path $PSScriptRoot 'executable.sha256')).Trim()
if ((Get-FileHash -Algorithm SHA256 -LiteralPath $exe).Hash -ne $expected) {
    throw 'The extracted executable differs from the build'
}
if ((Get-Content -Raw -LiteralPath (Join-Path $dir 'zml-version.txt')).Trim() -cne $Version) {
    throw 'Unexpected Windows version'
}
$probe = Join-Path $PSScriptRoot 'running_update.exe'
Copy-Item -LiteralPath $Archive -Destination $dir
& $probe --verify-package $dir
if ($LASTEXITCODE -ne 0) { throw "Updater rejected the ZIP ($LASTEXITCODE)" }
& $probe
if ($LASTEXITCODE -ne 0) { throw "Temporary replacement test failed ($LASTEXITCODE)" }

$process = Start-Process -FilePath $exe -WorkingDirectory $dir -PassThru
try {
    $deadline = [DateTime]::UtcNow.AddSeconds(45)
    do {
        Start-Sleep -Milliseconds 300
        $process.Refresh()
        if ($process.HasExited) { throw "Application exited early ($($process.ExitCode))" }
    } until ($process.MainWindowHandle -ne 0 -or [DateTime]::UtcNow -gt $deadline)
    if ($process.MainWindowHandle -eq 0 -or !$process.Responding) { throw 'No responsive application window' }
    Write-Host "Opened ZML $Version in Windows x64"
    if (!$process.CloseMainWindow() -or !$process.WaitForExit(15000) -or $process.ExitCode -ne 0) {
        throw 'Application failed to exit cleanly'
    }
} finally {
    if (!$process.HasExited) { $process.Kill() }
    $process.Dispose()
}
