@echo off
setlocal
python -B "%~dp0cascaded.py" %*
exit /b %ERRORLEVEL%
