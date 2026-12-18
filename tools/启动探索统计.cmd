@echo off
setlocal
cd /d "%~dp0.."
py -3 -B -X utf8 tools\discovery_web.py --open
if errorlevel 1 pause
