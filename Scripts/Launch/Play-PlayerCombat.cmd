@echo off
setlocal
pushd "%~dp0..\.." || exit /b 1
set "APP=%UE_5_9_ROOT%\Engine\Binaries\Win64\UnrealEditor.exe"
if not exist "%APP%" set "APP=D:\Program Files\Epic\UE_5.9\Engine\Binaries\Win64\UnrealEditor.exe"
if not exist "%APP%" set "APP=%ProgramFiles%\Epic Games\UE_5.9\Engine\Binaries\Win64\UnrealEditor.exe"
if not exist "%APP%" (
    echo Set UE_5_9_ROOT to the UE 5.9 installation directory.
    pause
    exit /b 1
)
rem Reuse Main's tutorial checkpoint. Use "Play-PlayerCombat.cmd camp" for free swings.
set "MAP=/Game/Main?AesirRetry=1?AesirRetryLesson=AesirCombatTutorial_UAID_B025AA7DC8C0051C03_1094053552"
if /i "%~1"=="camp" set "MAP=/Game/Main?AesirRetry=1"
if /i "%~1"=="journey" set "MAP=/Game/Main"
if /i "%~1"=="boss" set "MAP=/Game/Main?AesirRetry=1?AesirRetryGate=AesirBossDropGate_UAID_B025AA7DC8C0051C03_1094068553"
set "POLICY="
if /i "%~2"=="BT" set "POLICY=-AesirBossPolicy=BT"
if /i "%~2"=="RL" set "POLICY=-AesirBossPolicy=RL -AesirBossManaged -AesirBossRequestTimeout=0.75"
start "Aesir Warden - Combat" "%APP%" "%CD%\AesirWarden.uproject" "%MAP%" -game -windowed -ResX=1440 -ResY=810 -NoSplash -NoLiveCoding -NoP4 -DisablePlugins=RiderLink %POLICY% -ExecCmds="DisableAllScreenMessages,t.MaxFPS 60"
popd
