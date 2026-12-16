$ErrorActionPreference = 'Stop'
$work = Join-Path $PSScriptRoot '../build/zoom-gui'
New-Item -ItemType Directory -Force -Path $work | Out-Null
python -m PyInstaller --clean --noconfirm --onefile --windowed --noupx --name ZoomInstaller --distpath $PSScriptRoot --workpath $work --specpath $work (Join-Path $PSScriptRoot 'installer.py')
if($LASTEXITCODE){throw 'ZoomInstaller packaging failed'}
