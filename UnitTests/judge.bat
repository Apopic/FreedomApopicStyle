@echo off
rem Replays the recorded plays in UnitTests\Replays without showing a window and
rem checks that the judgement results are the same as when they were recorded.
rem Needs the built game (x64\Release\FreedomApopicStyle) with the Default skin.
rem   judge.bat            use x64\Release\FreedomApopicStyle\FreedomApopicStyle.exe
rem   judge.bat <exe>      use another build of the game
setlocal
set "GAME=%~1"
if "%GAME%"=="" set "GAME=%~dp0..\x64\Release\FreedomApopicStyle\FreedomApopicStyle.exe"
if not exist "%GAME%" (
    echo The game was not found: %GAME%
    exit /b 2
)
set "REPORT=%TEMP%\fas-check-replays-%RANDOM%.txt"
start "" /wait "%GAME%" --check-replays "%~dp0Replays" --report "%REPORT%"
set "CODE=%ERRORLEVEL%"
if exist "%REPORT%" (
    powershell -NoProfile -Command "Get-Content -Encoding UTF8 -LiteralPath $env:REPORT"
    del "%REPORT%"
) else (
    echo The game ended without writing a result.
    if "%CODE%"=="0" set "CODE=2"
)
exit /b %CODE%
