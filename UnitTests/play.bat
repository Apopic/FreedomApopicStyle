@echo off
rem Plays the game by a script (UnitTests\Scripts\*.txt) without a window or sound:
rem song select, playing with simulated hits, records, replays, Dan and reloading the song list.
rem The game runs in a temporary folder (a copy of the exe, the Default skin and test songs),
rem on a separate desktop, so it does not touch your settings or records.
rem   play.bat                 every script, with x64\Release\FreedomApopicStyle\FreedomApopicStyle.exe
rem   play.bat <exe>           every script, with another build of the game
rem   play.bat <exe> <script>  one script
setlocal
set "GAME=%~1"
if "%GAME%"=="" set "GAME=%~dp0..\x64\Release\FreedomApopicStyle\FreedomApopicStyle.exe"
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0play.ps1" -Game "%GAME%" -Script "%~2"
exit /b %ERRORLEVEL%
