@echo off
rem Builds and runs the host tests (x64, AddressSanitizer). Never touches device hardware.
rem   build_host_tests.cmd         all of them
rem   build_host_tests.cmd NAME    one of soc_profile_test, spmi_test, haptics_test, driver_test, cli_test, studio_test, studio_ui_test
rem   build_host_tests.cmd studio_ui_test DIR   also writes pictures of every page
rem   build_host_tests.cmd studio_app  only builds the x64 EpiHapticsStudio.exe for studio_app_test.py
setlocal
if not defined EWDK set "EWDK=H:"
rem mutation_check.py brings the environment along, because setting it up takes longer than a test.
if not defined EPI_BUILD_ENV call "%EWDK%\BuildEnv\SetupBuildEnv.cmd" amd64 >nul 2>&1
@echo off
set "KIT=%EWDK%\Program Files\Windows Kits\10"
set "INCLUDE=%INCLUDE%;%KIT%\Include\10.0.28000.0\ucrt;%KIT%\Include\10.0.28000.0\um;%KIT%\Include\10.0.28000.0\shared;%KIT%\Include\10.0.28000.0\winrt"
set "LIB=%LIB%;%KIT%\Lib\10.0.28000.0\ucrt\x64;%KIT%\Lib\10.0.28000.0\um\x64"
for %%D in ("%~dp0..") do set "ROOT=%%~fD"
set "TESTS=%~1"
if not defined TESTS set "TESTS=soc_profile_test spmi_test haptics_test driver_test cli_test studio_test studio_ui_test"
for %%T in (%TESTS%) do call :run %%T %2 || exit /b 1
echo HOST_TESTS_OK: %TESTS%
exit /b 0

:run
set "OUT=%ROOT%\build\test\%1"
if not exist "%OUT%" mkdir "%OUT%"
if "%1"=="studio_app" (
  "%KIT%\bin\10.0.28000.0\x64\rc.exe" /nologo /I "%KIT%\Include\10.0.28000.0\um" /I "%KIT%\Include\10.0.28000.0\shared" /fo "%OUT%\studio.res" "%ROOT%\src\studio\studio.rc" || exit /b 1
  cl /nologo /EHsc /W4 /WX /O2 /MT /std:c++17 /permissive- /utf-8 /DUNICODE /D_UNICODE /Fo"%OUT%\\" /Fe"%OUT%\EpiHapticsStudio.exe" "%ROOT%\src\studio\studio.cxx" "%OUT%\studio.res" ^
   /link /SUBSYSTEM:WINDOWS /MANIFEST:NO kernel32.lib user32.lib hid.lib advapi32.lib gdi32.lib shell32.lib ole32.lib uuid.lib d2d1.lib dwrite.lib dwmapi.lib || exit /b 1
  exit /b 0
)
rem Only driver.cxx includes ^<wdf.h^>; the fakes shadow the kit.
set "FAKES="
if "%1"=="driver_test" set "FAKES=/I"%ROOT%\tests\fakes""
cl /nologo %FAKES% /EHsc /W4 /WX /O2 /Zi /MT /fsanitize=address /std:c++17 /permissive- /utf-8 /Fo"%OUT%\\" /Fd"%OUT%\\" /Fe"%OUT%\%1.exe" "%ROOT%\tests\%1.cxx" /link /INCREMENTAL:NO || exit /b 1
"%OUT%\%1.exe" %2 || exit /b 1
exit /b 0
