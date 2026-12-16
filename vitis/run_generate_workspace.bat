@echo off
setlocal
rem Create/build an empty workspace, then open Vitis.
call "%~dp0run_xsct_checked.bat" generate-open %*
set "result=%ERRORLEVEL%"
rem Started by double-click or from PowerShell: wait before the window closes.
echo %cmdcmdline% | findstr /i /c:"/c \"\"" >nul && pause
exit /b %result%
