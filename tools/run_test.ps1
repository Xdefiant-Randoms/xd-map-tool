param([Parameter(Mandatory = $true)][string]$Exe)

$TimeoutMs = 120000

$info = New-Object System.Diagnostics.ProcessStartInfo
$info.FileName = $Exe
$info.WorkingDirectory = Split-Path -Parent $Exe
$info.UseShellExecute = $false
$process = [System.Diagnostics.Process]::Start($info)

if (-not $process.WaitForExit($TimeoutMs)) {
	try { $process.Kill() } catch {}
	$process.WaitForExit()
	Write-Host "error: $(Split-Path -Leaf $Exe) timed out after $($TimeoutMs / 1000) s"
	Remove-Item -Force -ErrorAction SilentlyContinue $Exe
	exit 1
}

if ($process.ExitCode -ne 0) {
	Write-Host "error: $(Split-Path -Leaf $Exe) failed with exit code $($process.ExitCode)"
	Remove-Item -Force -ErrorAction SilentlyContinue $Exe
	exit 1
}
exit 0
