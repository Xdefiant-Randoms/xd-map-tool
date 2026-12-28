param([string]$Version = "v1.77.2")

$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSScriptRoot
$deps = Join-Path $root "deps\filament"
$temp = Join-Path $env:TEMP "filament-$Version"
New-Item -ItemType Directory -Force $deps, $temp | Out-Null

$base = "https://github.com/google/filament/releases/download/$Version"
foreach ($name in @("filament-$Version-windows.tgz", "filament-$Version-web.tgz")) {
	$file = Join-Path $temp $name
	if (-not (Test-Path $file)) {
		Write-Host "downloading $name"
		Invoke-WebRequest "$base/$name" -OutFile $file
	}
}

Push-Location $deps
tar -xzf (Join-Path $temp "filament-$Version-windows.tgz") LICENSE README.md include lib/x86_64/mt lib/x86_64/mtd `
	bin/matc.exe bin/cmgen.exe bin/matinfo.exe bin/mipgen.exe bin/resgen.exe
New-Item -ItemType Directory -Force web | Out-Null
tar -xzf (Join-Path $temp "filament-$Version-web.tgz") -C web
Pop-Location
Set-Content -Path (Join-Path $deps "VERSION") -Value $Version
Write-Host "Filament $Version in $deps"
