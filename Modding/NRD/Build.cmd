@echo off
setlocal
cd /d "%~dp0"
set "ARK_NRD_SOURCE=%~1"
if not defined ARK_NRD_SOURCE set "ARK_NRD_SOURCE=E:\games\ark\game\Modding\ArkNRD"
call "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat"
if errorlevel 1 exit /b 1
if not exist Build\Shaders mkdir Build\Shaders
set "MINHOOK_SOURCE=%ARK_NRD_SOURCE%\ThirdParty\MinHook"
set "NRD_INCLUDES=%ARK_NRD_SOURCE%\ThirdParty\NRD\Include"
cl /nologo /O2 /MD /EHsc /std:c++17 /LD /I"%ARK_NRD_SOURCE%\Source" /I"%NRD_INCLUDES%" /I"%ARK_NRD_SOURCE%\ThirdParty\NRD\Integration" /I"%ARK_NRD_SOURCE%\ThirdParty\NRI\Include" /Fo:Build\ /Fe:Build\NrdGpuBackend-v4.dll GpuBackend.cpp "%ARK_NRD_SOURCE%\Source\NrdGpuFallback.cpp" /link /IMPLIB:Build\NrdGpuBackend-v4.lib "%ARK_NRD_SOURCE%\ThirdParty\Lib\NRD.lib" "%ARK_NRD_SOURCE%\ThirdParty\Lib\NRI.lib" d3d12.lib dxgi.lib d3dcompiler.lib
if errorlevel 1 exit /b 1
cl /nologo /c /O2 /MT /I"%MINHOOK_SOURCE%\include" /Fo:Build\ "%MINHOOK_SOURCE%\src\buffer.c" "%MINHOOK_SOURCE%\src\hook.c" "%MINHOOK_SOURCE%\src\trampoline.c" "%MINHOOK_SOURCE%\src\hde\hde64.c"
if errorlevel 1 exit /b 1
cl /nologo /O2 /MT /EHsc /std:c++17 /LD /I"%ARK_NRD_SOURCE%\Source" /I"%MINHOOK_SOURCE%\include" /I"%NRD_INCLUDES%" /Fo:Build\Reflections.obj /Fe:Build\SN2NRD.dll Reflections.cpp Build\buffer.obj Build\hook.obj Build\trampoline.obj Build\hde64.obj
if errorlevel 1 exit /b 1
cl /nologo /O2 /MT /EHsc /std:c++17 /Fo:Build\LoadReflections.obj /Fe:Build\LoadReflections.exe LoadReflections.cpp bcrypt.lib
if errorlevel 1 exit /b 1
for %%F in (NRD.dll NRI.dll) do (
    copy /y "%ARK_NRD_SOURCE%\.build\bin\%%F" Build\ >nul
    if errorlevel 1 exit /b 1
)
for %%F in (PrepareCS PrepareNoConfidenceCS UnpackCS DebugUnpackCS CopyFallbackCS) do (
    copy /y "%ARK_NRD_SOURCE%\.build\shaders\%%F.dxil" Build\Shaders\ >nul
    if errorlevel 1 exit /b 1
)
if not defined SN2_NRD_DXC set "SN2_NRD_DXC=C:\Program Files (x86)\Windows Kits\10\bin\10.0.26100.0\x64\dxc.exe"
"%SN2_NRD_DXC%" -T cs_6_6 -E UnpackCS -Fo Build\Shaders\UnpackMomentCS.dxil UnpackReflections.hlsl
if errorlevel 1 exit /b 1
"%SN2_NRD_DXC%" -T cs_6_6 -E UnpackCS -DBLEND_NATIVE=1 -Fo Build\Shaders\BlendCS.dxil UnpackReflections.hlsl
if errorlevel 1 exit /b 1
"%SN2_NRD_DXC%" -T cs_6_6 -E DebugUnpackCS -Fo Build\Shaders\DebugMomentCS.dxil UnpackReflections.hlsl
if errorlevel 1 exit /b 1
"%SN2_NRD_DXC%" -T cs_6_6 -E KeepNativeOutputCS -Fo Build\Shaders\FallbackMomentCS.dxil UnpackReflections.hlsl
if errorlevel 1 exit /b 1
if not exist Build\Shaders\Translucency mkdir Build\Shaders\Translucency
for %%F in (UnpackCS DebugUnpackCS CopyFallbackCS UnpackMomentCS DebugMomentCS FallbackMomentCS BlendCS) do (
    copy /y "Build\Shaders\%%F.dxil" Build\Shaders\Translucency\ >nul
    if errorlevel 1 exit /b 1
)
for %%F in (PrepareCS PrepareNoConfidenceCS) do (
    "%SN2_NRD_DXC%" -T cs_6_6 -E %%F -I "%ARK_NRD_SOURCE%\ThirdParty\NRD\Shaders" -Fo "Build\Shaders\Translucency\%%F.dxil" PrepareTranslucency.hlsl
    if errorlevel 1 exit /b 1
)
call :BuildSignal AOScalar ShortRangeAO.hlsl -DBENT_NORMAL=0
if errorlevel 1 exit /b 1
call :BuildSignal AOBentNormal ShortRangeAO.hlsl -DBENT_NORMAL=1
if errorlevel 1 exit /b 1
call :BuildSignal MegaLights MegaLights.hlsl
if errorlevel 1 exit /b 1
for %%F in (NRD NRI MinHook) do (
    copy /y "%ARK_NRD_SOURCE%\ThirdParty\%%F\LICENSE.txt" "Build\%%F-LICENSE.txt" >nul
    if errorlevel 1 exit /b 1
)
exit /b 0

:BuildSignal
set "NRD_SHADER_DIR=Build\Shaders\%~1"
if not exist "%NRD_SHADER_DIR%" mkdir "%NRD_SHADER_DIR%"
"%SN2_NRD_DXC%" -T cs_6_6 -E PrepareCS %~3 -I "%ARK_NRD_SOURCE%\ThirdParty\NRD\Shaders" -Fo "%NRD_SHADER_DIR%\PrepareNoConfidenceCS.dxil" "%~2"
if errorlevel 1 exit /b 1
"%SN2_NRD_DXC%" -T cs_6_6 -E UnpackCS %~3 -I "%ARK_NRD_SOURCE%\ThirdParty\NRD\Shaders" -Fo "%NRD_SHADER_DIR%\UnpackCS.dxil" "%~2"
if errorlevel 1 exit /b 1
"%SN2_NRD_DXC%" -T cs_6_6 -E UnpackCS %~3 -DBLEND_NATIVE=1 -I "%ARK_NRD_SOURCE%\ThirdParty\NRD\Shaders" -Fo "%NRD_SHADER_DIR%\BlendCS.dxil" "%~2"
if errorlevel 1 exit /b 1
copy /y "%NRD_SHADER_DIR%\PrepareNoConfidenceCS.dxil" "%NRD_SHADER_DIR%\PrepareCS.dxil" >nul
if errorlevel 1 exit /b 1
for %%F in (DebugUnpackCS CopyFallbackCS UnpackMomentCS DebugMomentCS FallbackMomentCS) do (
    copy /y "Build\Shaders\FallbackMomentCS.dxil" "%NRD_SHADER_DIR%\%%F.dxil" >nul
    if errorlevel 1 exit /b 1
)
exit /b 0
