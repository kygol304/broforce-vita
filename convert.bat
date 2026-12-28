@echo off
rem Converts your own copy of Broforce for the PS Vita port:  convert.bat ["folder of the game"]
setlocal
cd /d "%~dp0"
set V=converter\cache\venv
set P=
where py >nul 2>nul && set P=py -3
if not defined P where python >nul 2>nul && set P=python
if not defined P goto nopython
%P% -c "import sys; sys.exit(sys.version_info < (3, 11))" 2>nul
if errorlevel 1 goto nopython
if exist "%V%\ready" goto run
echo Preparing Python (only the first time)
%P% -m venv --clear "%V%" || goto failed
"%V%\Scripts\python.exe" -m pip install -q --disable-pip-version-check -r converter\requirements.txt || goto failed
echo ok> "%V%\ready"
:run
"%V%\Scripts\python.exe" converter\convert.py %*
goto end
:nopython
echo Python 3.11 or newer is needed. Get it from https://www.python.org/downloads/ and tick "Add python.exe to PATH".
goto end
:failed
echo Could not prepare Python. Check the Internet connection and start again.
:end
pause
