param(
    [switch]$Release,
    [string]$PublisherThumbprint,
    [ValidateSet("x64","arm64","both")][string]$Architecture="both"
)
$ErrorActionPreference="Stop"
Set-Location -LiteralPath $PSScriptRoot
$version="2.1.0"
New-Item -ItemType Directory -Force build, dist | Out-Null

function Get-PinnedFile([string]$Url, [string]$File, [string]$Digest) {
    if (-not (Test-Path -LiteralPath $File)) {
        curl.exe -fsSL --retry 3 $Url -o $File
        if ($LASTEXITCODE) { throw "Download failed for $File" }
    }
    if ((Get-FileHash -LiteralPath $File).Hash -ne $Digest) { throw "Checksum mismatch for $File" }
}
$compiler="llvm-mingw-20261215-ucrt-x86_64"
Get-PinnedFile "https://github.com/mstorsjo/llvm-mingw/releases/download/20261215/$compiler.zip" "build/compiler.zip" "3a8a99a53ba23f48e8f9c41214e3170a97aeb1b0b7d9dd2eb4e2c514669a2797"
if (-not (Test-Path "build/$compiler/bin/clang++.exe")) {
    tar.exe -xf build/compiler.zip -C build
    if ($LASTEXITCODE) { throw "Compiler extraction failed" }
}
$tools=(Resolve-Path "build/$compiler/bin").Path
Get-PinnedFile "https://github.com/GameTechDev/PresentMon/releases/download/v2.6.1/PresentMon-2.6.1-x64.exe" "PresentMon.exe" "809C339627136CB618B1C702A330045614D90BED42A9A4C74F0D817D8142845A"
Get-PinnedFile "https://raw.githubusercontent.com/nlohmann/json/v3.12.0/single_include/nlohmann/json.hpp" "build/json.hpp" "AAF127C04CB31C406E5B04A63F1AE89369FCCDE6D8FA7CDDA1ED4F32DFC5DE63"
Get-PinnedFile "https://raw.githubusercontent.com/nlohmann/json/v3.12.0/LICENSE.MIT" "build/json-license.txt" "46A65CFFD1EA955132D95A8DD921640714A8D6B537D2E4E482D31145AE95B603"
Get-PinnedFile "https://raw.githubusercontent.com/GameTechDev/PresentMon/v2.6.1/LICENSE.txt" "build/PresentMon.txt" "4c949341b1893c8c6ad82f7fb4eedf622cd1fd9c22a9af8f19b2dac19d1947b6"
Get-PinnedFile "https://raw.githubusercontent.com/GameTechDev/PresentMon/v2.6.1/THIRD_PARTY.txt" "build/PresentMon-third-party.txt" "e039937f1a2fc2eb8f24a25b4229551a5a8056026d2da878507e20269eb56267"

if ($Release) {
    $public=[Security.Cryptography.X509Certificates.X509Certificate2]::new((Resolve-Path 'release-cert.pem').Path)
    $key=Get-Item -LiteralPath "Cert:\CurrentUser\My\$($public.Thumbprint)"
    if (-not $PublisherThumbprint) { $PublisherThumbprint=$key.Thumbprint }
    $publisher=Get-Item -LiteralPath "Cert:\CurrentUser\My\$PublisherThumbprint"
    if (-not $publisher.HasPrivateKey -or $publisher.NotAfter -lt (Get-Date)) { throw "Missing current publisher identity" }
}

function Write-ReleaseManifest($File,$Kind,$Name) {
    $digest=(Get-FileHash -LiteralPath $File).Hash.ToLowerInvariant()
    $message=[Text.Encoding]::ASCII.GetBytes("NekoFPS|$Kind|$version|$digest")
    $rsa=[Security.Cryptography.X509Certificates.RSACertificateExtensions]::GetRSAPrivateKey($key)
    try {
        $signed=$rsa.SignData($message,[Security.Cryptography.HashAlgorithmName]::SHA256,[Security.Cryptography.RSASignaturePadding]::Pkcs1)
    } finally {
        $rsa.Dispose()
    }
    [ordered]@{version=$version; sha256=$digest; signature=[Convert]::ToBase64String($signed)} |
        ConvertTo-Json | Set-Content -Encoding ASCII "dist/$Name.json"
}

function Sign-Output([string]$File) {
    if (-not $Release) { return }
    $signature=Set-AuthenticodeSignature -FilePath $File -Certificate $publisher -HashAlgorithm SHA256
    $local=$publisher.Thumbprint -eq $public.Thumbprint -and $signature.StatusMessage -match "root certificate which is not trusted"
    if ($signature.SignerCertificate.Thumbprint -ne $publisher.Thumbprint -or ($signature.Status -ne "Valid" -and -not $local)) {
        throw $signature.StatusMessage
    }
    Write-Host $signature.StatusMessage
}

foreach ($arch in @("x64","arm64")) {
    if ($Architecture -ne "both" -and $Architecture -ne $arch) { continue }
    $target=if ($arch -eq "x64") { "x86_64" } else { "aarch64" }
    $folder="build/package-$arch"
    $setupStage="build/setup-$arch"
    $exe="$folder/Neko FPS.exe"
    $svcExe="$setupStage/service.exe"
    $zip="dist/Neko-FPS-Windows-$arch.zip"
    $setupExe="dist/Neko-FPS-Setup-$arch.exe"
    New-Item -ItemType Directory -Force "$folder/notices",$setupStage | Out-Null
    & "$tools/$target-w64-mingw32-windres.exe" -I . native/app.rc -O coff -o "build/app-$arch.o"
    if ($LASTEXITCODE) { throw "Resource build failed" }
    & "$tools/$target-w64-mingw32-clang++.exe" -std=c++20 -O2 -static -s -municode -mwindows -DUNICODE -D_UNICODE -Ibuild -Wall -Wno-missing-field-initializers native/main.cpp "build/app-$arch.o" -lgdiplus -lcomctl32 -lcomdlg32 -lwinhttp -lcrypt32 -lbcrypt -lole32 -loleaut32 -luuid -o $exe
    if ($LASTEXITCODE) { throw "Compilation failed for $arch" }
    if ((Get-Item $exe).VersionInfo.ProductVersion -ne $version) { throw "Resource version mismatch" }
    Sign-Output $exe

    & "$tools/$target-w64-mingw32-windres.exe" -I . native/service.rc -O coff -o "build/service-$arch.o"
    if ($LASTEXITCODE) { throw "Service resource build failed" }
    & "$tools/$target-w64-mingw32-clang++.exe" -std=c++20 -O2 -static -s -municode -DUNICODE -D_UNICODE -Wall -Wno-missing-field-initializers native/service.cpp "build/service-$arch.o" -ladvapi32 -o $svcExe
    if ($LASTEXITCODE) { throw "Service compilation failed for $arch" }
    if ((Get-Item $svcExe).VersionInfo.ProductVersion -ne $version) { throw "Service version mismatch" }
    Sign-Output $svcExe

    Copy-Item -LiteralPath "LICENSE","Quick start.txt" -Destination $folder
    Copy-Item -LiteralPath "build/PresentMon.txt","build/PresentMon-third-party.txt","build/json-license.txt" -Destination "$folder/notices"
    Copy-Item -LiteralPath "build/$compiler/LICENSE.TXT" -Destination "$folder/notices/llvm.txt"
    Compress-Archive -LiteralPath $exe,"$folder/Quick start.txt","$folder/LICENSE","$folder/notices" -DestinationPath $zip -Force
    Copy-Item -LiteralPath $exe -Destination "dist/Neko-FPS-$arch.exe"

    Copy-Item -LiteralPath $exe -Destination "$setupStage/app.exe" -Force
    Copy-Item -LiteralPath "build/$compiler/LICENSE.TXT" -Destination "$setupStage/llvm.txt" -Force
    & "$tools/$target-w64-mingw32-windres.exe" -I $setupStage -I . native/setup.rc -O coff -o "build/setup-$arch.o"
    if ($LASTEXITCODE) { throw "Installer resource build failed" }
    & "$tools/$target-w64-mingw32-clang++.exe" -std=c++20 -O2 -static -s -municode -mwindows -DUNICODE -D_UNICODE -Wall -Wno-missing-field-initializers native/setup.cpp "build/setup-$arch.o" -lcomctl32 -lole32 -loleaut32 -lshell32 -luuid -ladvapi32 -o $setupExe
    if ($LASTEXITCODE) { throw "Installer compilation failed for $arch" }
    if ((Get-Item $setupExe).VersionInfo.ProductVersion -ne $version) { throw "Installer version mismatch" }
    Sign-Output $setupExe

    if ($Release) {
        Write-ReleaseManifest $exe "native-$arch" "latest-$arch"
        $name=if ($arch -eq "x64") {"latest"} else {"latest-zip-arm64"}
        Write-ReleaseManifest $zip "windows-$arch" $name
        Write-ReleaseManifest $setupExe "setup-$arch" "latest-setup-$arch"
    }
    Write-Host "Built $zip and $setupExe"
}
if ($Architecture -ne "arm64") {
    & "$tools/x86_64-w64-mingw32-clang++.exe" -std=c++20 -static -DUNICODE -D_UNICODE -Ibuild native/tests.cpp build/app-x64.o -lwinhttp -lcrypt32 -lbcrypt -lole32 -luuid -o build/tests.exe
    if ($LASTEXITCODE) { throw "Test compilation failed" }
    if ($Release) {
        & ./build/tests.exe dist/latest-x64.json dist/Neko-FPS-x64.exe
    } else {
        & ./build/tests.exe
    }
    if ($LASTEXITCODE) { throw "Tests failed" }
}
