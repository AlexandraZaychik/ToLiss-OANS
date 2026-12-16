$ErrorActionPreference = 'Stop'
if ($env:VSCMD_ARG_TGT_ARCH -ne 'x64' -or !(Get-Command rc.exe -ErrorAction SilentlyContinue)) {
    $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio/Installer/vswhere.exe'
    $vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
    if (!$vs) { throw 'Visual Studio C++ x64 build tools are required' }
    Import-Module (Join-Path $vs 'Common7/Tools/Microsoft.VisualStudio.DevShell.dll')
    Enter-VsDevShell -VsInstallPath $vs -SkipAutomaticLocation -DevCmdArguments '-arch=x64 -host_arch=x64'
}
$work = Join-Path $PSScriptRoot '../build/zoom-native'
New-Item -ItemType Directory -Force -Path $work | Out-Null
Push-Location $work
try {
    python -B "$PSScriptRoot/native_resources.py" .
    if ($LASTEXITCODE) { throw 'Template generation failed' }
    rc.exe /nologo zoom.rc
    if ($LASTEXITCODE) { throw 'Resource compilation failed' }
    $libs = 'user32.lib','gdi32.lib','ole32.lib','shell32.lib','uuid.lib','cabinet.lib','bcrypt.lib'
    cl.exe /nologo /std:c++20 /EHsc /utf-8 /O1 /Gy /Gw /MT /DUNICODE /D_UNICODE /D_WIN32_WINNT=0x0A00 "$PSScriptRoot/native.cpp" zoom.res /Fe:ZoomInstaller.exe /link /SUBSYSTEM:WINDOWS /OPT:REF /OPT:ICF @libs
    if ($LASTEXITCODE) { throw 'Native installer compilation failed' }
    Copy-Item -LiteralPath ./ZoomInstaller.exe -Destination $PSScriptRoot -Force
} finally {
    Pop-Location
}
