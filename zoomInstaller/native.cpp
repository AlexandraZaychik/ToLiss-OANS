#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <compressapi.h>
#include <bcrypt.h>
#include <tlhelp32.h>
#include <shlobj.h>
#include <shobjidl.h>
#pragma comment(linker, "/manifestdependency:\"type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")
#include <shellapi.h>
#include "zoom_core.hpp"
void resources(){
    auto r=FindResourceW(nullptr,MAKEINTRESOURCEW(101),RT_RCDATA);
    check(r!=nullptr);
    auto p=(BYTE*)LockResource(LoadResource(nullptr,r));
    auto n=SizeofResource(nullptr,r);
    check(p && n>4);
    string raw(*(DWORD*)p,0);
    DECOMPRESSOR_HANDLE h{};
    check(CreateDecompressor(COMPRESS_ALGORITHM_LZMS,nullptr,&h));
    SIZE_T size{};
    auto ok=Decompress(h,p+4,n-4,raw.data(),raw.size(),&size);
    CloseDecompressor(h);
    check(ok && size==raw.size());
    parseResources(raw);
}
string sha(const string& bytes){
    BYTE hash[32];
    check(bytes.size()<=MAXDWORD && BCryptHash(BCRYPT_SHA256_ALG_HANDLE,nullptr,0,
        (PUCHAR)bytes.data(),(ULONG)bytes.size(),hash,32)==0);
    string out;
    for(auto b:hash) for(int i:{b>>4,b&15}) out+="0123456789ABCDEF"[i];
    return out;
}
void safePath(const Path& root,const Path& p){
    for(Path q=p;q!=root;q=q.parent_path()){
        check(!q.empty() && q!=q.parent_path());
        auto a=GetFileAttributesW(q.c_str());
        check(a==INVALID_FILE_ATTRIBUTES?GetLastError()==ERROR_FILE_NOT_FOUND:!(a&FILE_ATTRIBUTE_REPARSE_POINT));
    }
}
void writeFile(const Path& path,const string& bytes,bool replace){
    Path temp=path;
    temp+=L".tmp."+to_wstring(GetCurrentProcessId());
    HANDLE h=CreateFileW(temp.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);
    if(h==INVALID_HANDLE_VALUE)throw runtime_error("create");
    DWORD written=0;
    bool ok=bytes.size()<=MAXDWORD && WriteFile(h,bytes.data(),(DWORD)bytes.size(),&written,nullptr) &&
        written==bytes.size() && FlushFileBuffers(h);
    CloseHandle(h);
    if(!ok || !MoveFileExW(temp.c_str(),path.c_str(),replace?MOVEFILE_REPLACE_EXISTING:0)){
        DeleteFileW(temp.c_str());throw runtime_error("write");
    }
}
void offline(){
    auto h=CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS,0);
    PROCESSENTRY32W entry{sizeof(entry)};
    bool running=false;
    bool listed=Process32FirstW(h,&entry)!=FALSE;
    if(listed){
        do{if(!_wcsicmp(entry.szExeFile,L"X-Plane.exe"))running=true;}while(Process32NextW(h,&entry));
    }
    auto err=GetLastError();
    CloseHandle(h);
    if(!listed || running || err!=ERROR_NO_MORE_FILES)
        throw wstring(tr(L"请确认 X-Plane 已关闭。",L"Could not confirm that X-Plane is closed."));
}
bool isAcf(const Path& path){
    return !_wcsicmp(path.extension().c_str(),L".acf");
}
HWND win,box,pick,install,removeBtn,restoreBtn,language,label,statusLine,supported;
Path preference;
thread worker;
wstring message;
bool success;
constexpr UINT done=WM_APP+1;
void refresh(){
    SetWindowTextW(supported,tr(L"适用机模",L"Supported aircraft"));
    SetWindowTextW(label,tr(L"机模目录（包含 .acf 文件）",L"Aircraft folder containing the .acf file"));
    SetWindowTextW(language,tr(L"English",L"简体中文"));
    SetWindowTextW(pick,tr(L"浏览…",L"Browse…"));
    SetWindowTextW(install,tr(L"添加OANS模型",L"Add OANS model"));
    SetWindowTextW(removeBtn,tr(L"删除OANS模型",L"Remove OANS model"));
    SetWindowTextW(restoreBtn,tr(L"还原备份",L"Restore backup"));
    SetWindowTextW(statusLine,tr(L"操作前请关闭 X-Plane。",L"Close X-Plane before making changes."));
}
void browse(){
    IFileOpenDialog* dialog=nullptr;
    if(FAILED(CoCreateInstance(CLSID_FileOpenDialog,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&dialog))))return;
    dialog->SetOptions(FOS_PICKFOLDERS|FOS_FORCEFILESYSTEM|FOS_PATHMUSTEXIST);
    IShellItem* item=nullptr;
    if(SUCCEEDED(dialog->Show(win)) && SUCCEEDED(dialog->GetResult(&item))){
        PWSTR path=nullptr;
        if(SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH,&path))){
            SetWindowTextW(box,path);CoTaskMemFree(path);
        }
        item->Release();
    }
    dialog->Release();
}
void controls(bool enabled){
    for(auto h:{box,pick,install,removeBtn,restoreBtn,language})EnableWindow(h,enabled);
}
void start(Operation operation){
    wchar_t path[32768]{};
    if(!GetWindowTextW(box,path,32768)){browse();return;}
    if(operation==Operation::restoreBackup && MessageBoxW(win,restoreWarning(),
        tr(L"还原备份",L"Restore backup"),MB_OKCANCEL|MB_ICONWARNING|MB_DEFBUTTON2)!=IDOK)return;
    controls(false);
    SetWindowTextW(statusLine,tr(L"正在校验和处理机模文件…",L"Checking and processing aircraft files…"));
    worker=thread([folder=wstring(path),operation]{
        success=false;
        try{
            auto model=change(folder,operation);
            message=model+completed(operation);
            message+=tr(L" 请重新启动 X-Plane。",L" Restart X-Plane.");
            success=true;
        }catch(const wstring& e){message=e;}
        catch(...){message=tr(L"无法处理机模，请检查版本、目录和读写权限。",L"Check aircraft version, folder and file permissions.");}
        PostMessageW(win,done,static_cast<WPARAM>(operation),0);
    });
}
LRESULT CALLBACK proc(HWND h,UINT msg,WPARAM wp,LPARAM lp){
    if(msg==WM_CTLCOLORSTATIC){
        SetBkColor((HDC)wp,GetSysColor(COLOR_WINDOW));
        return (LRESULT)GetSysColorBrush(COLOR_WINDOW);
    }
    if(msg==done){
        worker.join();controls(true);refresh();
        const auto title=!success && static_cast<Operation>(wp)==Operation::remove
            ?tr(L"删除OANS模型失败",L"Could not remove OANS model"):L"OANS ZOOM";
        MessageBoxW(h,message.c_str(),title,success?MB_ICONINFORMATION:MB_ICONERROR);
        return 0;
    }
    if(msg==WM_COMMAND && !worker.joinable()){
        switch(LOWORD(wp)){
        case 1:browse();break;
        case 2:start(Operation::add);break;
        case 3:start(Operation::remove);break;
        case 6:start(Operation::restoreBackup);break;
        case 4:
            zh=!zh;refresh();
            if(!preference.empty()){
                error_code ec;
                fs::create_directories(preference.parent_path(),ec);
                ofstream(preference,ios::out)<<(zh?"zh":"en");
            }
            break;
        }
        return 0;
    }
    if(msg==WM_DROPFILES){
        auto drop=(HDROP)wp;
        wchar_t path[32768];
        if(!worker.joinable() && DragQueryFileW(drop,0,path,32768))SetWindowTextW(box,path);
        DragFinish(drop);return 0;
    }
    if(msg==WM_CLOSE && worker.joinable())return 0;
    if(msg==WM_DESTROY){PostQuitMessage(0);return 0;}
    return DefWindowProcW(h,msg,wp,lp);
}
int WINAPI wWinMain(HINSTANCE app,HINSTANCE,PWSTR,int show){
    SetProcessDPIAware();
    CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
    zh=PRIMARYLANGID(GetUserDefaultUILanguage())==LANG_CHINESE;
    PWSTR dir=nullptr;
    if(SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData,0,nullptr,&dir))){
        preference=Path(dir)/L"OANS/zoom-language.txt";CoTaskMemFree(dir);
        string lang;
        if(ifstream in(preference);in>>lang && (lang=="en"||lang=="zh"))zh=lang=="zh";
    }
    try{resources();}catch(...){
        MessageBoxW(nullptr,tr(L"安装资源损坏。",L"Invalid installer resources."),L"OANS ZOOM",MB_ICONERROR);
        return 1;
    }
    WNDCLASSW wc{};
    wc.hInstance=app;wc.lpfnWndProc=proc;wc.lpszClassName=L"OANSZoom";
    wc.hCursor=LoadCursorW(nullptr,IDC_ARROW);wc.hbrBackground=(HBRUSH)(COLOR_WINDOW+1);
    RegisterClassW(&wc);
    auto scale=[](int x){return MulDiv(x,GetDpiForSystem(),96);};
    DWORD style=WS_CAPTION|WS_SYSMENU|WS_MINIMIZEBOX;
    RECT rc={0,0,scale(580),scale(314)};
    AdjustWindowRect(&rc,style,FALSE);
    win=CreateWindowW(wc.lpszClassName,L"OANS  /  ZOOM",style,CW_USEDEFAULT,CW_USEDEFAULT,
        rc.right-rc.left,rc.bottom-rc.top,nullptr,nullptr,app,nullptr);
    if(!win)return 1;
    HFONT font=CreateFontW(-scale(16),0,0,0,FW_NORMAL,0,0,0,DEFAULT_CHARSET,0,0,CLEARTYPE_QUALITY,0,L"Segoe UI");
    auto control=[&](LPCWSTR type,int id,int x,int y,int w,int height,DWORD extra=0){
        HWND child=CreateWindowExW(id==5?WS_EX_CLIENTEDGE:0,type,L"",WS_CHILD|WS_VISIBLE|(id?WS_TABSTOP:0)|extra,
            scale(x),scale(y),scale(w),scale(height),win,(HMENU)(INT_PTR)id,app,nullptr);
        SendMessageW(child,WM_SETFONT,(WPARAM)font,TRUE);
        return child;
    };
    supported=control(L"STATIC",0,22,20,400,24);
    auto row=[&](int y,LPCWSTR brand,LPCWSTR models){
        SetWindowTextW(control(L"STATIC",0,22,y,90,23),brand);
        SetWindowTextW(control(L"STATIC",0,120,y,438,23),models);
    };
    row(50,L"ToLiss",L"A320   ·   A321   ·   A330-900   ·   A340-600");
    row(74,L"LR",L"A330-300");
    row(98,L"Calibra",L"A330-200");
    label=control(L"STATIC",0,22,133,536,24);
    language=control(L"BUTTON",4,452,14,106,32);
    box=control(L"EDIT",5,22,165,420,32,ES_AUTOHSCROLL);
    pick=control(L"BUTTON",1,452,164,106,34);
    statusLine=control(L"STATIC",0,22,212,538,38);
    install=control(L"BUTTON",2,22,257,170,37,BS_DEFPUSHBUTTON);
    removeBtn=control(L"BUTTON",3,205,257,170,37);
    restoreBtn=control(L"BUTTON",6,388,257,170,37);
    refresh();
    int argc=0;
    auto argv=CommandLineToArgvW(GetCommandLineW(),&argc);
    if(argc>1)SetWindowTextW(box,argv[1]);
    LocalFree(argv);
    DragAcceptFiles(win,TRUE);
    ShowWindow(win,show);SetFocus(box);
    MSG msg;
    while(GetMessageW(&msg,nullptr,0,0)>0){
        if(!IsDialogMessageW(win,&msg)){TranslateMessage(&msg);DispatchMessageW(&msg);}
    }
    DeleteObject(font);CoUninitialize();
    return 0;
}
