param([string]$CompilerPath)
$ErrorActionPreference = 'Stop'
$projectRoot = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
if (-not $CompilerPath) { $CompilerPath = Join-Path $projectRoot 'build\tools\InnoSetup\ISCC.exe' }
if (-not (Test-Path -LiteralPath $CompilerPath)) {
    throw 'Inno Setup compiler not found. Provide -CompilerPath to ISCC.exe (https://jrsoftware.org/inno-setup/downloads).'
}
$appVersion = (Get-Content -LiteralPath (Join-Path $projectRoot 'VERSION') -Raw).Trim()
if ($appVersion -notmatch '^\d+\.\d+\.\d+$') { throw 'VERSION must contain major.minor.patch.' }
$buildDir = Join-Path $projectRoot 'build\package-app'
& cmake -S $projectRoot -B $buildDir -G 'Visual Studio 17 2022' -A x64 "-DPBC_VERSION=$appVersion" -DPBC_STORE=OFF
if ($LASTEXITCODE -ne 0) { throw 'CMake configure failed.' }
& cmake --build $buildDir --config Release
if ($LASTEXITCODE -ne 0) { throw 'Application build failed.' }
$appExe = Join-Path $buildDir 'Release\PersonalBroadcastController.exe'
if ((Get-Item -LiteralPath $appExe).VersionInfo.ProductVersion -ne $appVersion) { throw 'Executable version does not match VERSION.' }
$dist = Join-Path $projectRoot 'dist'
New-Item -ItemType Directory -Force -Path $dist | Out-Null
& $CompilerPath "/DAppVersion=$appVersion" "/DAppExe=$appExe" "/DOutputPath=$dist" (Join-Path $PSScriptRoot 'pbc.iss')
if ($LASTEXITCODE -ne 0) { throw 'Installer compilation failed.' }
$portableDir = Join-Path $dist "PersonalBroadcastController-$appVersion-portable"
New-Item -ItemType Directory -Force -Path $portableDir | Out-Null
Copy-Item -LiteralPath $appExe -Destination (Join-Path $portableDir 'PersonalBroadcastController.exe')
Copy-Item -LiteralPath (Join-Path $projectRoot 'LICENSE') -Destination $portableDir
Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'PORTABLE-START-HERE.txt') -Destination (Join-Path $portableDir 'START-HERE.txt')
Compress-Archive -LiteralPath $portableDir -DestinationPath (Join-Path $dist "PersonalBroadcastController-$appVersion-Portable-x64.zip") -Force
$installer = Join-Path $dist "PersonalBroadcastController-$appVersion-Setup-x64.exe"
Get-Item -LiteralPath $installer | Select-Object FullName,Length
Get-FileHash -LiteralPath $installer -Algorithm SHA256
