@echo off
rem Berry Burst Radio self-test: checks the station directory, streams, decoders, audio and radio sounds.
rem It saves "Berry Burst Radio self-test.txt" next to Berry Burst Radio.exe (or on the Desktop) and opens it.
cd /d "%~dp0"
echo Berry Burst Radio self-test is running. It takes about a minute. Please wait...
start "" /wait "%~dp0Berry Burst Radio.exe" --selftest --open-report
echo.
echo Press any key to close this window.
pause >nul
