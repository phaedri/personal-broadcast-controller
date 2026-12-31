$ErrorActionPreference='Stop'
$root=Split-Path $PSScriptRoot
$tag=(Get-Content (Join-Path $root VERSION) -Raw).Trim()
$file=Join-Path $root "dist\PersonalBroadcastController-$tag-Setup-x64.exe"
$hash=(Get-FileHash $file -Algorithm SHA256).Hash.ToLowerInvariant()
$key=[Security.Cryptography.CngKey]::Open('OPT-PBC-Release-v1')
$pub=[Convert]::ToBase64String($key.Export([Security.Cryptography.CngKeyBlobFormat]::EccPublicBlob))
if(!(Get-Content (Join-Path $root src/update-key.h) -Raw).Contains($pub)){throw 'Wrong signing key'}
$signer=[Security.Cryptography.ECDsaCng]::new($key)
try {
 $bytes=[Text.Encoding]::UTF8.GetBytes("PBC-x64|$tag|$hash")
 $sig=$signer.SignData($bytes,[Security.Cryptography.HashAlgorithmName]::SHA256)
 $feed=[ordered]@{version=$tag;sha256=$hash;signature=[Convert]::ToBase64String($sig)}
 [IO.File]::WriteAllText((Join-Path $root dist/latest.json),($feed | ConvertTo-Json -Compress),[Text.UTF8Encoding]::new($false))
} finally { $signer.Dispose(); $key.Dispose() }
