@echo off
setlocal
cd /d "%~dp0"
start "SeedLab Web Server" "%~dp0seedlab.exe" serve
for /l %%i in (1,1,2) do timeout /t 1 /nobreak >nul
start "" "http://127.0.0.1:8765/"
