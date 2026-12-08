@echo off
setlocal
rem The release's package, built on a PC with the game (a build needs its xbe): FightNight2-package.zip and its description, for
rem the release beside FightNight2Launcher.exe. Holds the runtime and the compiler, and no game code. Run build.bat first.
cd /d "%~dp0"
set "STAGE=out\package"
if exist "%STAGE%" rd /s /q "%STAGE%"
call "%~dp0prebuilt-test.bat" "%STAGE%" || exit /b 1
rd /s /q "%STAGE%\assets" 2>nul
rem FN2_ACCESS_ZIP = an FN2Access-*.zip (the fn2-access screen reader add-on): its files go in the accessibility
rem folder of the package, for players who want them to copy beside FightNight2.exe (a version.dll beside the exe
rem would load for everyone)
if defined FN2_ACCESS_ZIP (
    powershell -NoProfile -Command "Expand-Archive -Force -LiteralPath $env:FN2_ACCESS_ZIP -DestinationPath '%STAGE%\accessibility'" || (echo Unpacking %FN2_ACCESS_ZIP% failed. & exit /b 1)
    echo The screen reader add-on is in the accessibility folder of the package.
)
del /q FightNight2-package.zip FightNight2-package.zip.json 2>nul
tar -a -c -f FightNight2-package.zip -C "%STAGE%" . || (echo Making the zip failed. & exit /b 1)
powershell -NoProfile -Command "$f = Get-Item FightNight2-package.zip; $h = (Get-FileHash $f -Algorithm SHA256).Hash.ToLower(); '{\"size\": ' + $f.Length + ', \"sha256\": \"' + $h + '\"}' | Set-Content -Encoding ascii FightNight2-package.zip.json" || exit /b 1
for %%f in (FightNight2-package.zip) do echo FightNight2-package.zip: %%~zf bytes
echo To test: put it beside a launcher built by launcher.bat, in an empty folder.
echo To release: attach FightNight2-package.zip and FightNight2-package.zip.json to the tag's release.
endlocal
