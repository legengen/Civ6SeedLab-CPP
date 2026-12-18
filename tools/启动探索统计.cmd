@echo off
setlocal
cd /d "%~dp0.."
if exist "build-discovery-v4\discovery_probe.exe" (
  py -3 -B -X utf8 tools\discovery_web.py --build build-discovery-v4 --port 8780 --open
) else if exist "build-discovery-v3\discovery_probe.exe" (
  py -3 -B -X utf8 tools\discovery_web.py --build build-discovery-v3 --port 8778 --open
) else if exist "build-discovery-v2\discovery_probe.exe" (
  py -3 -B -X utf8 tools\discovery_web.py --build build-discovery-v2 --port 8776 --open
) else (
  py -3 -B -X utf8 tools\discovery_web.py --open
)
if errorlevel 1 pause
