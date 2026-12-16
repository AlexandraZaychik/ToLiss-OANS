import ctypes
import os
from pathlib import Path

PREF = Path(os.getenv('LOCALAPPDATA') or Path.home()) / 'OANS' / 'zoom-language.txt'

def preferred():
    try:
        saved = PREF.read_text(encoding='ascii').strip()
        if saved in ('zh', 'en'):
            return saved
    except (OSError, UnicodeError):
        pass
    return 'zh' if os.name == 'nt' and (ctypes.windll.kernel32.GetUserDefaultUILanguage() & 0x3ff) == 4 else 'en'

def remember(lang):
    try:
        PREF.parent.mkdir(exist_ok=True, parents=True)
        PREF.write_text(lang, encoding='ascii')
    except OSError:
        pass

TEXT = {
    'aircraft': ('适用机模', 'Supported aircraft'),
    'title': ('OANS · ZOOM 安装器', 'OANS · ZOOM Installer'),
    'guide': ('关闭 X-Plane 后，选择包含 .acf 文件的机模目录。', 'Close X-Plane, then select the aircraft folder containing the .acf file.'),
    'folder': ('选择机模目录', 'Select aircraft folder'),
    'browse': ('浏览…', 'Browse…'),
    'ready': ('原始 OBJ 将在同一目录备份为 .obj.oans_backup。', 'Each OBJ is backed up beside the original as .obj.oans_backup.'),
    'install': ('安装 ZOOM', 'Install ZOOM'),
    'restore': ('恢复原版', 'Restore original'),
    'busy': ('正在校验并处理模型，请稍候…', 'Checking and updating aircraft files…'),
    'failed': ('操作失败，请检查机模版本、文件权限和备份。', 'Update failed. Check the aircraft version, permissions and backups.'),
    'error': ('操作失败', 'Update failed'),
    'done': ('完成', 'Done'),
    'installed': ('{model} 已安装 ZOOM。', 'ZOOM installed for {model}.'),
    'restored': ('{model} 已恢复原版。', 'Original {model} files restored.'),
    'restart': ('请重新启动 X-Plane。', 'Restart X-Plane to apply the changes.'),
    'running': ('请先关闭 X-Plane。', 'Close X-Plane before continuing.'),
    'acf': ('请选择直接包含 .acf 文件的机模目录。', 'Select the aircraft folder that directly contains the .acf file.'),
    'missing': ('缺少模型文件或路径异常。', 'An aircraft file is missing or its path is invalid.'),
    'backup': ('缺少原始备份。', 'The original backup is missing.'),
    'conflict': ('模型或备份已变更，为避免覆盖，操作已停止。', 'The model or backup has changed. The operation stopped to avoid overwriting changes.'),
    'access': ('无法读写文件，请检查权限和文件占用。', 'Cannot access the file. Check permissions and whether it is in use.'),
    'process': ('无法检查 X-Plane 是否正在运行。', 'Could not check whether X-Plane is running.'),
    'invalid': ('机模版本不受支持，或 OBJ 结构与预期不符。', 'Unsupported aircraft version or unexpected OBJ structure.'),
}

def tr(lang, key, **values):
    return TEXT[key][lang == 'en'].format(**values)

class InstallerError(ValueError):
    pass

def describe(lang, exc):
    detail = ''
    if isinstance(exc, InstallerError):
        key, *details = exc.args
        detail = ' '.join(details)
    elif isinstance(exc, OSError):
        key = 'access'
        detail = str(exc.filename or exc.args[0]) if exc.args else ''
    elif str(exc).startswith(('Existing backup differs', 'OBJ changed since backup', 'File changed during patch')):
        key = 'conflict'
        detail = str(exc).partition(': ')[2]
    elif isinstance(exc, (ValueError, IndexError, StopIteration)):
        key = 'invalid'
        detail = str(exc).partition(': ')[2][:200]
    else:
        key = 'failed'
        detail = type(exc).__name__
    return tr(lang, key) + ('\n' + detail if detail else '')
