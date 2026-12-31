@echo off
rem Converts your own copy of Broforce for the PS Vita port:  convert.bat ["folder of the game"]
rem Nothing to install: the official Python goes in converter\cache, and nowhere else.
setlocal
cd /d "%~dp0"
set C=converter\cache
set P=%C%\python\tools\python.exe
set S=%SystemRoot%\System32
set U=https://api.nuget.org/v3-flatcontainer/python/3.14.11/python.3.14.11.nupkg
set H=8a4fa1ea5416120d30b6488ac4757cd0ccca3f132e3b7da22d696ccad30090ae
if exist "%C%\python\ready" goto run
echo Preparing Python (only the first time)
if not exist "%S%\curl.exe" goto old
if not exist "%S%\tar.exe" goto old
if not exist "%C%\python" mkdir "%C%\python"
"%S%\curl.exe" -fsSL --retry 3 -o "%C%\python.zip" %U% || goto failed
"%S%\certutil.exe" -hashfile "%C%\python.zip" SHA256 | "%S%\findstr.exe" /i %H% >nul || goto failed
"%S%\tar.exe" -xf "%C%\python.zip" -C "%C%\python" || goto failed
"%P%" -m pip install -q --disable-pip-version-check --no-warn-script-location -r converter\requirements.txt || goto failed
del "%C%\python.zip"
echo ok> "%C%\python\ready"
:run
"%P%" converter\convert.py %*
goto end
:old
echo This converter needs 64-bit Windows 10 (version 1803 or newer) or Windows 11.
goto end
:failed
echo Could not prepare Python. Check the Internet connection and start again.
:end
pause
