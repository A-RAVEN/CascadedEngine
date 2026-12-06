@echo off
setlocal
pushd "%~dp0" || exit /b 1
rem Use the project toolchain and generate native and managed bindings together.
python build.py %*
set "build_result=%errorlevel%"
popd
exit /b %build_result%
