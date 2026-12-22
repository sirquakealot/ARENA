@echo off
rem Builds and runs the standalone movement tests (section 50 A) with the same MSVC as the game.
setlocal
set ROOT=%~dp0..\..
set OUT=%~dp0bin
if not exist "%OUT%" mkdir "%OUT%"

set "PATH=%PATH%;%ProgramFiles(x86)%\Microsoft Visual Studio\Installer"
call "%VCVARS64%" >nul || exit /b 1

cl /nologo /std:c++20 /O2 /fp:precise /EHsc /W4 /WX /DQMOVECORE_API= ^
  /I "%ROOT%\Source\QMoveCore\Public" ^
  "%~dp0MoveTests.cpp" "%~dp0WeaponTests.cpp" "%~dp0ItemTests.cpp" "%~dp0BoxWorld.cpp" ^
  "%ROOT%\Source\QMoveCore\Private\QPmove.cpp" ^
  "%ROOT%\Source\QMoveCore\Private\QMoveSettings.cpp" ^
  "%ROOT%\Source\QMoveCore\Private\QRules.cpp" ^
  "%ROOT%\Source\QMoveCore\Private\QMoveNet.cpp" ^
  "%ROOT%\Source\QMoveCore\Private\QWeapons.cpp" ^
  "%ROOT%\Source\QMoveCore\Private\QItems.cpp" ^
  /Fo"%OUT%\\" /Fe"%OUT%\QMoveTests.exe" || exit /b 1

"%OUT%\QMoveTests.exe"
