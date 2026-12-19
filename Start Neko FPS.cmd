@echo off
if exist "%~dp0dist\Neko FPS.exe" (
    start "" "%~dp0dist\Neko FPS.exe"
) else if exist "%~dp0.venv\Scripts\pythonw.exe" (
    start "" "%~dp0.venv\Scripts\pythonw.exe" "%~dp0neko_fps.pyw"
) else (
    echo Run build.ps1 first to set up Neko FPS.
    pause
)
