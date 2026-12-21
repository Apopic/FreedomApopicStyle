@echo off
rem Build and run the unit tests. Needs Visual Studio with the C++ workload.
rem The build goes to x64\Tests\UnitTests\Release (kept apart from the folders that are distributed).
rem   run.bat                all tests
rem   run.bat Replay         tests whose name contains "Replay"
rem   run.bat --no-network   skip the tests that connect to a local server
setlocal
set "MSBUILD="
for /f "usebackq delims=" %%i in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -prerelease -products * -requires Microsoft.Component.MSBuild -find MSBuild\**\Bin\MSBuild.exe`) do set "MSBUILD=%%i"
if not defined MSBUILD (
    echo MSBuild was not found.
    exit /b 2
)
"%MSBUILD%" "%~dp0UnitTests.vcxproj" /p:Configuration=Release /p:Platform=x64 "/p:SolutionDir=%~dp0..\\" /m:2 /nologo /v:minimal
if errorlevel 1 exit /b 2
"%~dp0..\x64\Tests\UnitTests\Release\UnitTests.exe" %*
