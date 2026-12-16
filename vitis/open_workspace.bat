@echo off
setlocal
rem Open Vitis for the existing workspace.
call "%~dp0run_xsct_checked.bat" open %*
set "result=%ERRORLEVEL%"
rem Started by double-click or from PowerShell: wait before the window closes.
echo %cmdcmdline% | findstr /i /c:"/c \"\"" >nul && pause
exit /b %result%
