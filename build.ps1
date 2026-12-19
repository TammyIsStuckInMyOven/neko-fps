param([switch]$Release, [string]$PublisherThumbprint)
$ErrorActionPreference = "Stop"
Set-Location -LiteralPath $PSScriptRoot
$python = ".\.venv\Scripts\python.exe"
if (-not (Test-Path -LiteralPath $python)) {
    python -m venv .venv
    if ($LASTEXITCODE) { throw "Python environment creation failed" }
}
& $python -m pip install --disable-pip-version-check pyinstaller==6.22.3 pystray==0.19.5 pillow==13.0.0 cryptography==51.0.1
if ($LASTEXITCODE) { throw "Installing build dependencies failed" }
if (-not (Test-Path -LiteralPath PresentMon.exe)) {
    $url = "https://github.com/GameTechDev/PresentMon/releases/download/v2.6.1/PresentMon-2.6.1-x64.exe"
    Invoke-WebRequest -UseBasicParsing -Uri $url -OutFile PresentMon.exe
}
$expected = "809C339627136CB618B1C702A330045614D90BED42A9A4C74F0D817D8142845A"
if ((Get-FileHash PresentMon.exe).Hash -ne $expected) { throw "Check the PresentMon 2.6.1 x64 download." }

New-Item -ItemType Directory -Force build | Out-Null
& $python -c "import runpy; runpy.run_path('neko_fps.pyw')['tray_image']().save('build/neko.ico')"
if ($LASTEXITCODE) { throw "Creating the app icon failed" }
& $python -m PyInstaller --onefile --windowed --noconfirm --name "Neko FPS" --icon build/neko.ico --add-binary "PresentMon.exe;." --add-data "styles.json;." --add-data "release-cert.pem;." neko_fps.pyw
if ($LASTEXITCODE) { throw "Packaging Neko FPS failed" }
if ($Release) {
    $public = [Security.Cryptography.X509Certificates.X509Certificate2]::new((Resolve-Path 'release-cert.pem').Path)
    $key = Get-Item -LiteralPath "Cert:\CurrentUser\My\$($public.Thumbprint)"
    if (-not $PublisherThumbprint) { $PublisherThumbprint = $key.Thumbprint }
    $publisher = Get-Item -LiteralPath "Cert:\CurrentUser\My\$PublisherThumbprint"
    if (-not $publisher.HasPrivateKey -or $publisher.NotAfter -lt (Get-Date)) {
        throw "A current signing certificate with its private key is required."
    }
    $signature = Set-AuthenticodeSignature -FilePath "dist/Neko FPS.exe" -Certificate $publisher -HashAlgorithm SHA256
    $localSignature = $publisher.Thumbprint -eq $public.Thumbprint -and $signature.Status -eq "UnknownError" -and $signature.StatusMessage -match "root certificate which is not trusted"
    if ($signature.SignerCertificate.Thumbprint -ne $publisher.Thumbprint -or
        ($signature.Status -ne "Valid" -and -not $localSignature)) {
        throw "Windows signing failed. $($signature.StatusMessage)"
    }
    Write-Host $signature.StatusMessage
}
& $python package_windows.py
if ($LASTEXITCODE) { throw "Creating the portable ZIP failed" }
if ($Release) {
    $version = & $python -c "from updates import VERSION; print(VERSION)"
    if ($LASTEXITCODE) { throw "Could not read version" }
    $zip = Get-Item "dist/Neko-FPS-Windows-x64.zip"
    if ($zip.Length -gt 25MB) { throw "Release exceeds the download size limit" }
    $digest = (Get-FileHash -LiteralPath $zip.FullName -Algorithm SHA256).Hash.ToLowerInvariant()
    $message = [Text.Encoding]::ASCII.GetBytes("NekoFPS|windows-x64|$version|$digest")
    $rsa = [Security.Cryptography.X509Certificates.RSACertificateExtensions]::GetRSAPrivateKey($key)
    try {
        $signed = $rsa.SignData($message, [Security.Cryptography.HashAlgorithmName]::SHA256,
            [Security.Cryptography.RSASignaturePadding]::Pkcs1)
    } finally {
        $rsa.Dispose()
    }
    [ordered]@{version=$version; sha256=$digest; signature=[Convert]::ToBase64String($signed)} |
        ConvertTo-Json | Set-Content -Encoding ASCII "dist/latest.json"
}
