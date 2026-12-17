$ErrorActionPreference = 'Stop'
$repo = Split-Path $PSScriptRoot -Parent
$zip = Join-Path $repo 'build\MttVDD.zip'
$asset = 'https://github.com/VirtualDrivers/Virtual-Display-Driver/releases/download/26.12.2/VirtualDisplayDriver-x64.Driver.Only.zip'
$sha = 'cbd79708437d8b431343f602e48cc80806f6d0238930adaa5e0f5ca26c2f18ce'
if (!(Test-Path -LiteralPath $zip)) { Invoke-WebRequest -Uri $asset -OutFile $zip -TimeoutSec 45 }
if ((Get-FileHash -LiteralPath $zip -Algorithm SHA256).Hash -ine $sha) { throw 'MttVDD archive SHA-256 mismatch.' }
$dest = Join-Path $repo 'build\SetupPayload'
New-Item -Path $dest -ItemType Directory -Force | Out-Null
Add-Type -AssemblyName System.IO.Compression.FileSystem
$archive = [IO.Compression.ZipFile]::OpenRead($zip)
try {
  foreach ($name in 'MttVDD.inf','MttVDD.cat','MttVDD.dll') {
    $entries = @($archive.Entries | Where-Object { $_.Name -ieq $name })
    if ($entries.Count -ne 1) { throw "Expected only one $name archive entry." }
    [IO.Compression.ZipFileExtensions]::ExtractToFile($entries[0], (Join-Path $dest $name), $true)
  }
} finally { $archive.Dispose() }
$sig = Get-AuthenticodeSignature -LiteralPath (Join-Path $dest 'MttVDD.cat')
if ($sig.Status -ne 'Valid' -or $sig.SignerCertificate.Subject -notmatch '\bSignPath Foundation\b') { throw 'MttVDD release catalog signature not trusted.' }
Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'MttVDD-LICENSE.txt') -Destination $dest
