@echo off
setlocal
cd /d "%~dp0"

set "DEPLOY_DIR=C:\Games\kingpin2\joybots"

call build-kpx.cmd %*
if errorlevel 1 exit /b %errorlevel%

if not exist "%DEPLOY_DIR%" mkdir "%DEPLOY_DIR%"
if not exist "%DEPLOY_DIR%\personas" mkdir "%DEPLOY_DIR%\personas"
if not exist "%DEPLOY_DIR%\maps" mkdir "%DEPLOY_DIR%\maps"
if not exist "%DEPLOY_DIR%\knowledge" mkdir "%DEPLOY_DIR%\knowledge"
if not exist "%DEPLOY_DIR%\tricks" mkdir "%DEPLOY_DIR%\tricks"

copy /Y "build-kpx\gamex86.dll" "%DEPLOY_DIR%\gamex86.dll" >nul
del /Q "%DEPLOY_DIR%\personas\*.jbp" 2>nul
if exist "assets\personas\*" xcopy /Y /Q "assets\personas\*" "%DEPLOY_DIR%\personas\" >nul
if exist "assets\maps\*" xcopy /Y /Q "assets\maps\*" "%DEPLOY_DIR%\maps\" >nul
if exist "assets\tricks\*" xcopy /Y /Q "assets\tricks\*" "%DEPLOY_DIR%\tricks\" >nul
if exist "assets\*.cfg" copy /Y "assets\*.cfg" "%DEPLOY_DIR%\" >nul
if exist "assets\*.ini" copy /Y "assets\*.ini" "%DEPLOY_DIR%\" >nul
if exist "assets\*.txt" copy /Y "assets\*.txt" "%DEPLOY_DIR%\" >nul
if exist "assets\*.bat" copy /Y "assets\*.bat" "%DEPLOY_DIR%\" >nul

echo Deployed Joybots to %DEPLOY_DIR%
