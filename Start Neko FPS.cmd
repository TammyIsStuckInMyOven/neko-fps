@echo off
if exist "%~dp0dist\Neko FPS.exe" (
    start "" "%~dp0dist\Neko FPS.exe"
) else if exist "%~dp0dist\Neko-FPS-x64.exe" (
    start "" "%~dp0dist\Neko-FPS-x64.exe"
) else (
    echo Run build.ps1 first.
    pause
)
