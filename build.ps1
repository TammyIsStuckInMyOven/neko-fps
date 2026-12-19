$ErrorActionPreference = "Stop"
Set-Location -LiteralPath $PSScriptRoot
$python = ".\.venv\Scripts\python.exe"
if (-not (Test-Path -LiteralPath $python)) {
    python -m venv .venv
    if ($LASTEXITCODE) { throw "Python environment creation failed" }
}
& $python -m pip install --disable-pip-version-check pyinstaller==6.22.3 pystray==0.19.5 pillow==13.0.0
if ($LASTEXITCODE) { throw "Installing build dependencies failed" }

if (-not (Test-Path -LiteralPath PresentMon.exe)) {
    $url = "https://github.com/GameTechDev/PresentMon/releases/download/v2.6.1/PresentMon-2.6.1-x64.exe"
    Invoke-WebRequest -UseBasicParsing -Uri $url -OutFile PresentMon.exe
}
$expected = "809C339627136CB618B1C702A330045614D90BED42A9A4C74F0D817D8142845A"
if ((Get-FileHash PresentMon.exe).Hash -ne $expected) {
    throw "Unexpected PresentMon file. Check the v2.6.1 x64 download."
}
New-Item -ItemType Directory -Force build | Out-Null
& $python -c "import runpy; runpy.run_path('neko_fps.pyw')['tray_image']().save('build/neko.ico')"
if ($LASTEXITCODE) { throw "Creating the app icon failed" }
& $python -m PyInstaller --onefile --windowed --noconfirm --name "Neko FPS" --icon build/neko.ico --add-binary "PresentMon.exe;." neko_fps.pyw
if ($LASTEXITCODE) { throw "Packaging Neko FPS failed" }
& $python package_windows.py
if ($LASTEXITCODE) { throw "Creating the portable ZIP failed" }
