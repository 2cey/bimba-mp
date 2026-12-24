@echo off
rem Puts the webhook in ..\report-webhook.txt into the relay as its WEBHOOK secret. Nothing to type or paste.
cd /d "%~dp0"
if not exist ..\report-webhook.txt (echo There is no ..\report-webhook.txt & pause & exit /b 1)
call npx --yes wrangler login
if errorlevel 1 goto failed
call npx --yes wrangler secret put WEBHOOK < ..\report-webhook.txt
if errorlevel 1 goto failed
echo.
echo Done. The webhook is saved.
pause
exit /b 0
:failed
echo.
echo It did not work. Send the red lines above.
pause
exit /b 1
