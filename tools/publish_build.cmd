@echo off
rem tools\publish_build.cmd latest|stable [--check] [--skip-build] [--first]
rem From PowerShell or cmd: runs tools\publish_build.ps1, whatever this PC's script execution policy.
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0publish_build.ps1" %*
exit /b %ERRORLEVEL%
