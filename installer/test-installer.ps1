$ErrorActionPreference = 'Stop'
$projectRoot = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
$testRoot = Join-Path $projectRoot 'build\installer-test'
$installDir = Join-Path $testRoot 'install'
$settingsDir = Join-Path $testRoot 'preferences'
$compiler = Join-Path $projectRoot 'build\tools\InnoSetup\ISCC.exe'
$registry = 'HKCU:\Software\PersonalBroadcastController\InstallerTests'
$uninstallKey = 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Uninstall\PBC-Installer-Isolated-Test_is1'
$shortcutName = 'PBC Installer Test.lnk'
$startLink = Join-Path ([Environment]::GetFolderPath('Programs')) $shortcutName
$desktopLink = Join-Path ([Environment]::GetFolderPath('Desktop')) $shortcutName
foreach ($ownedPath in @($installDir,$registry,$uninstallKey,$startLink,$desktopLink)) {
    if (Test-Path -LiteralPath $ownedPath) { throw "Test target already exists; refusing to overwrite: $ownedPath" }
}
New-Item -ItemType Directory -Path $testRoot,$settingsDir -Force | Out-Null

function Assert-True([bool]$Condition,[string]$Message) {
    if (-not $Condition) { throw $Message }
    Add-Content -LiteralPath (Join-Path $testRoot 'results.txt') -Value "PASS: $Message"
}
function Invoke-Package([string]$File,[string]$Arguments) {
    # Inno's uninstaller runs a second-phase child from a temporary directory.
    # -Wait tracks the process tree; Process.WaitForExit only waits for the launcher.
    $process = Start-Process -FilePath $File -ArgumentList $Arguments -WorkingDirectory $testRoot -WindowStyle Hidden -Wait -PassThru
    if ($process.ExitCode -ne 0) { throw "Package exited with $($process.ExitCode): $File" }
}
function Real-PreferencesHash {
    $path=Join-Path $env:LOCALAPPDATA 'PersonalBroadcastController\settings.json'
    if (Test-Path -LiteralPath $path) { return (Get-FileHash -LiteralPath $path).Hash }
    return 'missing'
}
function Real-StartupValue {
    return (Get-ItemProperty -LiteralPath 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Run' -Name PersonalBroadcastController -ErrorAction SilentlyContinue).PersonalBroadcastController
}
function Test-Uninstaller {
    $command=(Get-ItemProperty -LiteralPath $uninstallKey).UninstallString
    if ($command -notmatch '^"([^\"]+)"$') { throw 'Unexpected isolated uninstaller command.' }
    $path=[IO.Path]::GetFullPath($Matches[1])
    if (-not $path.StartsWith($installDir+'\',[StringComparison]::OrdinalIgnoreCase)) { throw 'Uninstaller escaped the isolated test install.' }
    return $path
}
$beforePreferences=Real-PreferencesHash
$beforeStartup=Real-StartupValue
Set-Content -LiteralPath (Join-Path $testRoot 'results.txt') -Value 'Isolated installer lifecycle validation'

foreach ($version in @('0.1.0','0.1.1')) {
    $buildDir=Join-Path $testRoot "app-$version"
    & cmake -S $projectRoot -B $buildDir -G 'Visual Studio 17 2022' -A x64 "-DPBC_VERSION=$version" | Out-Null
    if ($LASTEXITCODE -ne 0) { throw 'Test configure failed.' }
    & cmake --build $buildDir --config Release | Out-Null
    if ($LASTEXITCODE -ne 0) { throw 'Test application build failed.' }
    $exe=Join-Path $buildDir 'Release\PersonalBroadcastController.exe'
    & $compiler /Qp /DInstallerTest "/DTestRoot=$testRoot" "/DAppVersion=$version" "/DAppExe=$exe" "/DOutputPath=$testRoot" (Join-Path $PSScriptRoot 'pbc.iss') | Out-Null
    if ($LASTEXITCODE -ne 0) { throw 'Test installer build failed.' }
}

$settingsFile=Join-Path $settingsDir 'settings.json'
Set-Content -LiteralPath $settingsFile -Value '{"version":1,"autoBroadcast":false,"fixture":"preserve me"}'
$settingsHash=(Get-FileHash -LiteralPath $settingsFile).Hash
$customImage=Join-Path $testRoot 'user-holding-image.png'
Copy-Item -LiteralPath (Join-Path $projectRoot 'img\PBC_app_28.png') -Destination $customImage
$installArgs='/VERYSILENT /SUPPRESSMSGBOXES /NORESTART /CURRENTUSER /TASKS="desktopicon"'
Invoke-Package (Join-Path $testRoot 'PBC-Test-0.1.0.exe') ($installArgs+' /LOG="'+(Join-Path $testRoot 'install.log')+'"')
$installedExe=Join-Path $installDir 'PersonalBroadcastController.exe'
Assert-True ((Get-Item -LiteralPath $installedExe).VersionInfo.ProductVersion -eq '0.1.0') 'Fresh install has the expected executable version'
Assert-True ((Test-Path -LiteralPath $startLink) -and (Test-Path -LiteralPath $desktopLink)) 'Start menu and optional desktop shortcuts exist'
$shell=New-Object -ComObject WScript.Shell
Assert-True ($shell.CreateShortcut($startLink).TargetPath -eq $installedExe) 'Start menu shortcut targets the installed executable'
Assert-True ((Get-ItemProperty -LiteralPath $uninstallKey).DisplayVersion -eq '0.1.0') 'Per-user Installed apps entry has the expected version'
Assert-True (-not (Test-Path -LiteralPath $registry)) 'Fresh install did not enable startup'
Assert-True ((Get-FileHash -LiteralPath $settingsFile).Hash -eq $settingsHash) 'Fresh install preserves pre-existing preferences'
Invoke-Package $installedExe '--self-test'
Assert-True ((Get-Content -LiteralPath (Join-Path $testRoot 'self-test.txt') -Raw).StartsWith('PASS:')) 'Installed executable initializes Windows capture and graphics'

New-Item -Path $registry -Force | Out-Null
$portableCommand='"'+(Join-Path $testRoot 'old-portable\PersonalBroadcastController.exe')+'" --windows-startup'
New-ItemProperty -LiteralPath $registry -Name Startup -Value $portableCommand -PropertyType String | Out-Null
Invoke-Package (Join-Path $testRoot 'PBC-Test-0.1.1.exe') ($installArgs+' /PBCUPDATE=1 /LOG="'+(Join-Path $testRoot 'upgrade.log')+'"')
Assert-True ((Get-Content -LiteralPath (Join-Path $installDir 'self-test.txt') -Raw).StartsWith('PASS:')) 'Silent update launched the new executable'
Remove-Item -LiteralPath (Join-Path $installDir 'self-test.txt')
Assert-True ((Get-Item -LiteralPath $installedExe).VersionInfo.ProductVersion -eq '0.1.1') 'Upgrade replaces the executable with a newer version'
Assert-True ((Get-ItemProperty -LiteralPath $uninstallKey).DisplayVersion -eq '0.1.1') 'Upgrade updates the Installed apps version'
Assert-True ((Get-FileHash -LiteralPath $settingsFile).Hash -eq $settingsHash) 'Upgrade preserves preference bytes'
Assert-True ((Get-ItemProperty -LiteralPath $registry).Startup -eq ('"'+$installedExe+'" --windows-startup')) 'Existing startup opt-in migrates to the installed location'

$uninstaller=Test-Uninstaller
Invoke-Package $uninstaller ('/VERYSILENT /SUPPRESSMSGBOXES /NORESTART /LOG="'+(Join-Path $testRoot 'uninstall-keep.log')+'"')
Assert-True (-not (Test-Path -LiteralPath $installedExe)) 'Uninstall removes the application'
Assert-True (-not (Test-Path -LiteralPath $startLink) -and -not (Test-Path -LiteralPath $desktopLink)) 'Uninstall removes both shortcuts'
Assert-True (-not (Test-Path -LiteralPath $uninstallKey)) 'Uninstall removes the Installed apps entry'
Assert-True ($null -eq (Get-ItemProperty -LiteralPath $registry -Name Startup -ErrorAction SilentlyContinue)) 'Uninstall removes its own startup value'
Assert-True ((Get-FileHash -LiteralPath $settingsFile).Hash -eq $settingsHash) 'Default uninstall keeps preferences'

Invoke-Package (Join-Path $testRoot 'PBC-Test-0.1.1.exe') $installArgs
$uninstaller=Test-Uninstaller
Copy-Item -LiteralPath $settingsFile -Destination ($settingsFile+'.bak')
Copy-Item -LiteralPath $settingsFile -Destination ($settingsFile+'.tmp')
$unrelated=Join-Path $settingsDir 'keep-unrelated.txt'
Set-Content -LiteralPath $unrelated -Value 'Never delete arbitrary directory contents'
$redirected='"C:\OtherPBC\PersonalBroadcastController.exe" --windows-startup'
New-ItemProperty -LiteralPath $registry -Name Startup -Value $redirected -PropertyType String -Force | Out-Null
Invoke-Package $uninstaller ('/VERYSILENT /SUPPRESSMSGBOXES /NORESTART /REMOVEPREFERENCES=1 /LOG="'+(Join-Path $testRoot 'uninstall-remove.log')+'"')
Assert-True (-not (Test-Path -LiteralPath $settingsFile) -and -not (Test-Path -LiteralPath ($settingsFile+'.bak')) -and -not (Test-Path -LiteralPath ($settingsFile+'.tmp'))) 'Explicit uninstall preference removal removes only known settings files'
Assert-True ((Test-Path -LiteralPath $unrelated) -and (Test-Path -LiteralPath $customImage)) 'Uninstall preserves unrelated files and custom holding images'
Assert-True ((Get-ItemProperty -LiteralPath $registry).Startup -eq $redirected) 'Uninstall preserves a startup command redirected to another installation'
Remove-ItemProperty -LiteralPath $registry -Name Startup
Remove-Item -LiteralPath $registry
Assert-True ((Real-PreferencesHash) -eq $beforePreferences) 'Real user preference bytes are unchanged'
Assert-True ((Real-StartupValue) -eq $beforeStartup) 'Real Windows startup entry is unchanged'
Get-Content -LiteralPath (Join-Path $testRoot 'results.txt')
