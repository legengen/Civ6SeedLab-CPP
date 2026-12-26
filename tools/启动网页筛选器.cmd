@echo off
setlocal
cd /d "%~dp0"
"%~dp0seedlab.exe" serve --open
if errorlevel 1 pause
