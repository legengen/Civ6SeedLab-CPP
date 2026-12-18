@echo off
setlocal
cd /d "%~dp0.."
set "report=build-unified\dev-full-check"
if not exist "%report%\summary.json" if exist "build-discovery-v4\dev-full-check\summary.json" set "report=build-discovery-v4\dev-full-check"
py -3 -B -X utf8 tools\unified_web.py --build build-unified --report "%report%" --open
if errorlevel 1 pause
