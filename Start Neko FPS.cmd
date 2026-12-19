@echo off
set "NEKO_FPS_APP=%~dp0neko_fps.pyw"
powershell.exe -NoProfile -Command "$quoted = [char]34 + $env:NEKO_FPS_APP + [char]34; Start-Process -FilePath 'C:\Python314\pythonw.exe' -Verb RunAs -ArgumentList $quoted"
