@echo off
setlocal
rem Incrementally build, then program and run over JTAG.
rem Optional argument: Run_UltraZohm (the Tcl default).
call "%~dp0run_xsct_checked.bat" flash %*
set "result=%ERRORLEVEL%"
rem Started by double-click or from PowerShell: wait before the window closes.
echo %cmdcmdline% | findstr /i /c:"/c \"\"" >nul && pause
exit /b %result%
