param([string]$IdentityFile, [string]$SdkBin)
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot
$version = (Get-Content "$root\VERSION" -Raw).Trim()
if ($version -notmatch '^\d+\.\d+\.\d+$') { throw 'Expected major.minor.patch' }
if (!$SdkBin) {
    $SdkBin = (Get-ChildItem "${env:ProgramFiles(x86)}\Windows Kits\10\bin\*\x64\makeappx.exe" |
        Sort-Object { [version]$_.Directory.Parent.Name } -Descending | Select-Object -First 1).DirectoryName
}
if (!$SdkBin -or !(Test-Path "$SdkBin\makeappx.exe")) { throw 'Install the Windows 11 SDK or specify -SdkBin.' }
[xml]$manifest = Get-Content "$PSScriptRoot\AppxManifest.xml" -Raw
$pkg = $manifest.Package
$pkg.Identity.Version = "$version.0"
$label = 'preview'
if ($IdentityFile) {
    $id = Get-Content -LiteralPath $IdentityFile -Raw | ConvertFrom-Json
    foreach ($field in 'Name','Publisher','PublisherDisplayName','DisplayName') {
        if ([string]::IsNullOrWhiteSpace($id.$field)) { throw "Missing Partner Center field $field" }
    }
    $pkg.Identity.Name = $id.Name
    $pkg.Identity.Publisher = $id.Publisher
    $pkg.Properties.PublisherDisplayName = $id.PublisherDisplayName
    $pkg.Properties.DisplayName = $id.DisplayName
    $pkg.Applications.Application.VisualElements.DisplayName = $id.DisplayName
    $pkg.Applications.Application.Extensions.Extension.StartupTask.DisplayName = $id.DisplayName
    $label = 'store'
}
$build = "$root\build\store"
& cmake -S $root -B $build -G 'Visual Studio 17 2022' -A x64 -DPBC_STORE=ON "-DPBC_VERSION=$version"
if ($LASTEXITCODE) { throw 'Configure failed' }
& cmake --build $build --config Release
if ($LASTEXITCODE) { throw 'Build failed' }
$stage = Join-Path $build ([guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path "$stage\Assets","$root\dist" -Force | Out-Null
$manifest.Save("$stage\AppxManifest.xml")
Copy-Item "$build\Release\PersonalBroadcastController.exe","$root\LICENSE" -Destination $stage
Add-Type -AssemblyName System.Drawing
$icon = [System.Drawing.Image]::FromFile("$root\img\PBC_app_28.png")
try {
    foreach ($asset in @{StoreLogo=50;Square44=44;Square150=150}.GetEnumerator()) {
        $bitmap = [System.Drawing.Bitmap]::new($icon,[int]$asset.Value,[int]$asset.Value)
        try { $bitmap.Save("$stage\Assets\$($asset.Key).png",[System.Drawing.Imaging.ImageFormat]::Png) }
        finally { $bitmap.Dispose() }
    }
} finally { $icon.Dispose() }
$output = "$root\dist\PBC-$version-$label-x64.msix"
& "$SdkBin\makeappx.exe" pack /o /d $stage /p $output
if ($LASTEXITCODE) { throw 'MSIX validation or packaging failed' }
Write-Output "Unsigned $label package $output"
