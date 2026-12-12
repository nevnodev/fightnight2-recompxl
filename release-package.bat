@echo off
setlocal
rem The release's package, built on a PC with the game (a build needs its xbe): FightNight2-package.zip and its description, for
rem the release beside FightNight2Launcher.exe. Holds the runtime and the compiler, and no game code. Run build.bat first.
cd /d "%~dp0"
set "STAGE=out\package"
if exist "%STAGE%" rd /s /q "%STAGE%"
call "%~dp0prebuilt-test.bat" "%STAGE%" || exit /b 1
rd /s /q "%STAGE%\assets" 2>nul
rem the built-in screen reader speaks through NVDA with its controller client beside the exe (sdk runtime/core/speech.cpp;
rem put nvdaControllerClient64.dll from the NVDA controller client package in out\build\release first)
if not exist "out\build\release\nvdaControllerClient64.dll" echo out\build\release\nvdaControllerClient64.dll is missing: the screen reader needs it. & exit /b 1
copy /y "out\build\release\nvdaControllerClient64.dll" "%STAGE%\" >nul || exit /b 1
del /q FightNight2-package.zip FightNight2-package.zip.json 2>nul
tar -a -c -f FightNight2-package.zip -C "%STAGE%" . || (echo Making the zip failed. & exit /b 1)
powershell -NoProfile -Command "$f = Get-Item FightNight2-package.zip; $h = (Get-FileHash $f -Algorithm SHA256).Hash.ToLower(); '{\"size\": ' + $f.Length + ', \"sha256\": \"' + $h + '\"}' | Set-Content -Encoding ascii FightNight2-package.zip.json" || exit /b 1
for %%f in (FightNight2-package.zip) do echo FightNight2-package.zip: %%~zf bytes
echo To test: put it beside a launcher built by launcher.bat, in an empty folder.
echo To release: attach FightNight2-package.zip and FightNight2-package.zip.json to the tag's release.
endlocal
