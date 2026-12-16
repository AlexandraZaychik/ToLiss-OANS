from pathlib import Path
import subprocess
import sys
import tkinter as tk
from tkinter import ttk, filedialog, messagebox
from concurrent.futures import ThreadPoolExecutor
from efis_zoom import profile, apply
from language import preferred, remember, tr, describe, InstallerError

def change(folder, restore):
    try:
        if sys.platform == 'darwin':
            listing = subprocess.check_output(['/bin/ps', '-ax', '-o', 'comm='])
            running = any(line.rsplit(b'/', 1)[-1].lower() == b'x-plane' for line in listing.splitlines())
        else:
            listing = subprocess.check_output(['tasklist.exe', '/FI', 'IMAGENAME eq X-Plane.exe', '/NH'],
                                              creationflags=subprocess.CREATE_NO_WINDOW)
            running = b'x-plane.exe' in listing.lower()
    except (OSError, subprocess.SubprocessError) as exc:
        raise InstallerError('process') from exc
    if running:
        raise InstallerError('running')
    folder = folder.resolve()
    if not any(folder.glob('*.acf')):
        raise InstallerError('acf')
    model, files = profile(folder)
    for rel in files:
        obj = folder / rel
        bak = folder / (rel + '.oans_backup')
        if not obj.is_file() or folder not in obj.resolve().parents or obj.is_symlink() or bak.is_symlink():
            raise InstallerError('missing', rel)
        if not bak.is_file() and (restore or b'calibra/efis/' in obj.read_bytes()):
            raise InstallerError('backup', bak.name)
    apply(folder, folder / '.unused', files, restore, obj_only=True)
    return model

def main():
    root = tk.Tk()
    lang = preferred()
    state, model = 'ready', ''
    def text(key):
        return tr(lang, key, model=model.upper())
    def refresh():
        root.title(text('title'))
        aircraft.configure(text=text('aircraft'))
        switch.configure(text='English' if lang == 'zh' else '简体中文')
        for widget, key in ((guide,'guide'),(pick,'browse'),(install,'install'),(restore,'restore')):
            widget.configure(text=text(key))
        status.set(text(state))
    def toggle():
        nonlocal lang
        lang = 'en' if lang == 'zh' else 'zh'
        remember(lang)
        refresh()
    root.resizable(False, False)
    panel = ttk.Frame(root, padding=24)
    panel.pack()
    ttk.Label(panel, text='EFIS ZOOM',font=('Segoe UI',18,'bold')).grid(row=0,column=0,sticky='w')
    switch = ttk.Button(panel,command=toggle)
    switch.grid(row=0,column=1,sticky='e')
    info = ttk.Frame(panel)
    info.grid(row=1,column=0,columnspan=2,sticky='ew',pady=10)
    aircraft = ttk.LabelFrame(info,padding=(12,6))
    aircraft.pack(fill='x')
    for row, (brand, models) in enumerate((
        ('ToLiss', 'A320   ·   A321   ·   A330-900   ·   A340-600'),
        ('LR', 'A330-300'),
        ('Calibra', 'A330-200'),
    )):
        ttk.Label(aircraft,text=brand,font=('Segoe UI',10,'bold')).grid(
            row=row,column=0,sticky='w',padx=(0,20),pady=2)
        ttk.Label(aircraft,text=models).grid(row=row,column=1,sticky='w')
    guide = ttk.Label(info)
    guide.pack(anchor='w',pady=(12,0))
    path = tk.StringVar(value=sys.argv[1] if len(sys.argv)>1 else '')
    entry = ttk.Entry(panel,width=60,textvariable=path)
    entry.grid(row=2,column=0,sticky='ew',padx=(0,8))
    def browse():
        selected = filedialog.askdirectory(parent=root,title=text("folder"),mustexist=True)
        if selected:
            path.set(selected)
    pick = ttk.Button(panel,command=browse)
    pick.grid(row=2,column=1)
    status = tk.StringVar()
    ttk.Label(panel,textvariable=status).grid(row=3,column=0,columnspan=2,sticky='w',pady=16)
    pool = ThreadPoolExecutor(max_workers=1)
    def start(restore):
        nonlocal state
        if not path.get().strip():
            browse()
        if not path.get().strip():
            return
        for widget in controls:
            widget.configure(state='disabled')
        root.protocol('WM_DELETE_WINDOW',root.bell)
        state = 'busy'
        refresh()
        future = pool.submit(change, Path(path.get().strip().strip('"')), restore)
        def poll():
            nonlocal model, state
            if not future.done():
                root.after(120,poll)
                return
            for widget in controls:
                widget.configure(state='normal')
            root.protocol('WM_DELETE_WINDOW',root.destroy)
            try:
                model = future.result()
            except Exception as exc:
                state = 'failed'
                refresh()
                messagebox.showerror(text('error'), describe(lang, exc), parent=root)
            else:
                state = 'restored' if restore else 'installed'
                refresh()
                messagebox.showinfo(text('done'), status.get()+'\n'+text('restart'), parent=root)
        poll()
    install = ttk.Button(panel,command=lambda:start(False))
    restore = ttk.Button(panel,command=lambda:start(True))
    install.grid(row=4,column=0,sticky='e',padx=8)
    restore.grid(row=4,column=1)
    controls = entry,pick,install,restore
    refresh()
    root.mainloop()
    pool.shutdown()

if __name__ == '__main__':
    main()
