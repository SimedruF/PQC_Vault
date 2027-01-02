@echo off
rem Connects the browsers of the current user to PQC Wallet, or removes the connection.
rem Needs no administrator rights: it writes only below %LOCALAPPDATA% and HKEY_CURRENT_USER.
rem
rem   connect_browser.cmd              install or update, then wait for a key
rem   connect_browser.cmd /status      show what is installed
rem   connect_browser.cmd /uninstall   remove it
rem   /quiet as the second argument: do not wait for a key

setlocal EnableExtensions DisableDelayedExpansion
set "HOST=ro.pqcwallet.bridge"
set "SOURCE=%~dp0browser_bridge"
set "TARGET=%LOCALAPPDATA%\PQCWallet\browser_bridge"
set "REGTOOL=%SystemRoot%\System32\reg.exe"
set "RESULT=0"

if not defined LOCALAPPDATA (
    echo Error: LOCALAPPDATA is not set.
    set "RESULT=1"
    goto end
)
if /i "%~1"=="" goto install
if /i "%~1"=="/install" goto install
if /i "%~1"=="/quiet" goto install
if /i "%~1"=="/status" goto status
if /i "%~1"=="/uninstall" goto uninstall
echo Usage: connect_browser.cmd [/install ^| /status ^| /uninstall] [/quiet]
set "RESULT=2"
goto end

:install
call :require pqcwallet-bridge.exe
call :require chromium.json
call :require firefox.json
if not "%RESULT%"=="0" goto end
if not exist "%TARGET%\" mkdir "%TARGET%"
call :install_file pqcwallet-bridge.exe
call :install_file chromium.json
call :install_file firefox.json
if not "%RESULT%"=="0" goto end
rem Brave looks for programs in the key of Chrome.
call :register "Software\Google\Chrome" chromium.json "Chrome and Brave"
call :register "Software\Chromium" chromium.json "Chromium"
call :register "Software\Mozilla" firefox.json "Firefox"
if not "%RESULT%"=="0" goto end
echo.
echo Done. Next:
echo   1. In PQC Wallet: Settings, "Allow browsers on this computer to connect", Save Settings.
echo   2. In the browser, load the extension from the browser_extension directory.
echo README.txt has the details.
goto end

:require
if exist "%SOURCE%\%~1" exit /b
echo Error: browser_bridge\%~1 is missing. Extract the whole archive first.
set "RESULT=1"
exit /b

:install_file
copy /b /y "%SOURCE%\%~1" "%TARGET%\%~1" >nul
if not errorlevel 1 exit /b
echo Error: cannot write "%TARGET%\%~1". Close the browsers and try again.
set "RESULT=1"
exit /b

:register
"%REGTOOL%" add "HKCU\%~1\NativeMessagingHosts\%HOST%" /ve /t REG_SZ /d "%TARGET%\%~2" /f >nul
if errorlevel 1 (
    echo Error: %~3 could not be configured.
    set "RESULT=1"
) else (
    echo %~3: configured
)
exit /b

:status
if exist "%TARGET%\pqcwallet-bridge.exe" (echo Program: installed) else (echo Program: missing)
call :show "Software\Google\Chrome" "Chrome and Brave"
call :show "Software\Chromium" "Chromium"
call :show "Software\Mozilla" "Firefox"
goto end

:show
"%REGTOOL%" query "HKCU\%~1\NativeMessagingHosts\%HOST%" /ve >nul 2>nul
if errorlevel 1 (echo %~2: not configured) else (echo %~2: configured)
exit /b

:uninstall
call :forget "Software\Google\Chrome"
call :forget "Software\Chromium"
call :forget "Software\Mozilla"
if exist "%TARGET%\pqcwallet-bridge.exe" del /q "%TARGET%\pqcwallet-bridge.exe"
if exist "%TARGET%\chromium.json" del /q "%TARGET%\chromium.json"
if exist "%TARGET%\firefox.json" del /q "%TARGET%\firefox.json"
if exist "%TARGET%\pqcwallet-bridge.exe" (
    echo Error: the program is in use. Close the browsers and try again.
    set "RESULT=1"
    goto end
)
if exist "%TARGET%\" rmdir "%TARGET%" 2>nul
echo Removed. The vault and the extension are not changed.
goto end

:forget
"%REGTOOL%" delete "HKCU\%~1\NativeMessagingHosts\%HOST%" /f >nul 2>nul
exit /b

:end
if /i not "%~1"=="/quiet" if /i not "%~2"=="/quiet" pause
exit /b %RESULT%
