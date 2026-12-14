@echo off
setlocal

:: Builds and runs the Remix API header test (x86): remix_c.h and
:: remix_pending.h fit together (mostly compile-time checks). Output goes to
:: build\test_remix_header\, never into the wrapper or plugin DLLs.
::
:: Usage: tests\remix_header\build_test.bat

set "HERE=%~dp0"
for %%G in ("%HERE%..\..") do set "ROOT=%%~fG\"
set "SRC=%ROOT%src"
set "OUT=%ROOT%build\test_remix_header"

set "VCVARS="
for %%p in (
    "%ProgramFiles%\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvarsall.bat"
    "%ProgramFiles%\Microsoft Visual Studio\2022\Professional\VC\Auxiliary\Build\vcvarsall.bat"
    "%ProgramFiles%\Microsoft Visual Studio\2022\Enterprise\VC\Auxiliary\Build\vcvarsall.bat"
    "%ProgramFiles%\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvarsall.bat"
    "%ProgramFiles(x86)%\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvarsall.bat"
) do (
    if exist %%p set "VCVARS=%%~p"
)
if "%VCVARS%"=="" ( echo ERROR: Visual Studio 2022 not found & exit /b 1 )
call "%VCVARS%" x86 >nul 2>&1
if errorlevel 1 ( echo ERROR: vcvarsall.bat failed & exit /b 1 )

mkdir "%OUT%" 2>nul

cl /nologo /std:c++latest /W4 /WX /EHsc /MT /O2 /I"%ROOT%deps\bridge_api" ^
    /Fo"%OUT%\\" /Fe"%OUT%\remix_header_test.exe" ^
    "%HERE%remix_header_test.cpp"
if errorlevel 1 goto :fail

"%OUT%\remix_header_test.exe"
exit /b %errorlevel%

:fail
echo === test build FAILED ===
exit /b 1
