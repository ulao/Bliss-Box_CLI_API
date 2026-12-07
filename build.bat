@echo off
rem Build BlissBoxAPI_CLI.exe with Visual Studio 2022 (x64).
rem Adjust the vcvars path if your Visual Studio is elsewhere.

call "C:\Program Files\Microsoft Visual Studio\2022\Enterprise\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 goto novs

cl /nologo /O2 /MT /W3 BlissBoxAPI_CLI.c ^
   /link setupapi.lib hid.lib /OUT:BlissBoxAPI_CLI.exe
if errorlevel 1 goto failed

echo.
echo Built BlissBoxAPI_CLI.exe
goto end

:novs
echo Could not find vcvars64.bat. Edit this file with your Visual Studio path.
goto end

:failed
echo Build failed.
:end
