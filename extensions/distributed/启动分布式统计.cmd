@echo off
setlocal
cd /d "%~dp0..\.."
cmake -S . -B build-distributed -G "MinGW Makefiles" -DCMAKE_BUILD_TYPE=Release -DSEEDLAB_DISTRIBUTED=ON -DBUILD_TESTING=OFF || goto fail
cmake --build build-distributed --target seedlab_distributed --parallel 8 || goto fail
py -3 -B -X utf8 extensions\distributed\launch.py --build build-distributed --open %*
if not errorlevel 1 exit /b 0
:fail
pause
exit /b 1
