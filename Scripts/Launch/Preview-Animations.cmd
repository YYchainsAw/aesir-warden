@echo off
setlocal
pushd "%~dp0..\.." || exit /b 1
if not exist "Content\Aesir\Maps\AnimationPreview.umap" (
    echo Run Scripts\Editor\setup_animation_preview.py in UE 5.9 first.
    pause
    exit /b 1
)
set "APP=%UE_5_9_ROOT%\Engine\Binaries\Win64\UnrealEditor.exe"
if not exist "%APP%" set "APP=D:\Program Files\Epic\UE_5.9\Engine\Binaries\Win64\UnrealEditor.exe"
if not exist "%APP%" set "APP=%ProgramFiles%\Epic Games\UE_5.9\Engine\Binaries\Win64\UnrealEditor.exe"
if not exist "%APP%" (
    echo Set UE_5_9_ROOT to the UE 5.9 installation directory.
    pause
    exit /b 1
)
start "Aesir Warden Animation Preview" "%APP%" "%CD%\AesirWarden.uproject" /Game/Aesir/Maps/AnimationPreview -game -windowed -ResX=1440 -ResY=810 -NoSplash -NoLiveCoding -NoP4 -DisablePlugins=RiderLink -ExecCmds="DisableAllScreenMessages,t.MaxFPS 60"
popd
