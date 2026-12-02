@echo off
rem Starts an unpacked OBS folder with plugin conflict detection switched off (test builds only).
rem
rem usage: obs-bench.bat "<OBS folder>"      e.g. obs-bench.bat "C:\obs\33.0.3-bench"
rem
rem OBS looks for its data, plugin folders and portable_mode.txt relative to the working directory,
rem so it has to be started from bin\64bit of that folder.
if "%~1"=="" (
  echo usage: %~nx0 "^<OBS folder^>"
  exit /b 2
)
if not exist "%~1\bin\64bit\obs64.exe" (
  echo no obs64.exe in "%~1\bin\64bit"
  exit /b 1
)
set JEETBOT_BENCH_IGNORE_CONFLICT=1
cd /d "%~1\bin\64bit"
start "" obs64.exe
