#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <compressapi.h>
#include <bcrypt.h>
#include <tlhelp32.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <string_view>
#include <stdexcept>
#pragma comment(linker, "/manifestdependency:\"type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")
#include <shellapi.h>
#include <filesystem>
#include <fstream>
#include <map>
#include <vector>
#include <deque>
#include <charconv>
#include <thread>
#include <algorithm>
#include <cstdio>
using namespace std;
namespace fs = std::filesystem;
using Path = fs::path;
bool zh;
const wchar_t* tr(const wchar_t* cn,const wchar_t* en){return zh?cn:en;}
void check(bool ok){
    if(!ok) throw wstring(tr(L"文件版本、结构或备份不匹配。",L"Unsupported OBJ, invalid structure or conflicting backup."));
}
map<string,string> dataSet;
const string& getText(string key){return dataSet.at(key);}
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
    for(size_t i=0;i<size;){
        auto j=raw.find('\0',i), k=raw.find('\0',j+1);
        check(j<size && k<size);
        dataSet.emplace(raw.substr(i,j-i),raw.substr(j+1,k-j-1));
        i=k+1;
    }
}
string sha(const string& bytes){
    BYTE hash[32];
    check(bytes.size()<=MAXDWORD && BCryptHash(BCRYPT_SHA256_ALG_HANDLE,nullptr,0,
        (PUCHAR)bytes.data(),(ULONG)bytes.size(),hash,32)==0);
    string out;
    for(auto b:hash) for(int i:{b>>4,b&15}) out+="0123456789ABCDEF"[i];
    return out;
}
void subst(string& s,string_view a,string_view b){
    size_t i=0;
    while((i=s.find(a,i))!=string::npos){s.replace(i,a.size(),b);i+=b.size();}
}
void once(string& s,const string& a,const string& b){
    auto i=s.find(a);
    check(!a.empty() && i!=string::npos && s.find(a,i+a.size())==string::npos);
    s.replace(i,a.size(),b);
}
int num(string_view s){
    int v;
    auto r=from_chars(s.data(),s.data()+s.size(),v);
    check(r.ec==errc{} && r.ptr==s.data()+s.size() && v>=0 && v<100000000);
    return v;
}
vector<string_view> words(string_view line){
    vector<string_view> w;
    line=line.substr(0,line.find('#'));
    for(size_t i=0;(i=line.find_first_not_of(" \t\r",i))!=string::npos;){
        auto end=line.find_first_of(" \t\r",i);
        w.push_back(line.substr(i,end-i));
        i=end;
    }
    return w;
}
string norm(const vector<string_view>& w){
    string s;
    for(auto a:w){if(!s.empty())s+=' ';s+=a;}
    return s;
}
struct Part {string stock,tri; int start;};
struct Mesh {
    int nv=0,ni=0;
    size_t first=string::npos,last=0;
    string counts;
    map<string,Part> parts;
    Mesh(const string& s,string path="",string key=""){
        vector<string> vt;
        vector<int> idx;
        deque<string> prev;
        int depth=0, size=key=="panel"?33:key=="knob"?969:390;
        size_t history=key=="panel"?12:key=="knob"?10:1;
        string_view previous;
        for(size_t pos=0;pos<s.size();){
            auto end=s.find('\n',pos);
            auto line=string_view(s).substr(pos,end-pos);
            auto w=words(line);
            auto start=pos;
            pos=end==string::npos?s.size():end+1;
            if(w.empty()){previous=line;continue;}
            auto tag=w[0];
            if(tag=="POINT_COUNTS"){
                check(counts.empty() && w.size()==5);
                nv=num(w[1]);ni=num(w[4]);counts=line;
                if(key=="lamp"||key=="knob")check(w[2]=="0" && w[3]=="0");
            }
            if(tag=="VT"){
                check(w.size()==9);
                vt.push_back(key.empty()?"":norm(w));
            }else if(tag=="IDX" || tag=="IDX10"){
                check(w.size()==(tag=="IDX"?2:11));
                if(first==string::npos)first=start;
                last=pos-1;
                for(size_t j=1;j<w.size();++j){
                    int v=num(w[j]);check(v<nv);idx.push_back(v);
                }
            }else{
                if(tag=="ANIM_begin")++depth;
                if(tag=="ANIM_end")check(--depth>=0);
                bool candidate=false;
                if(tag=="TRIS"){
                    check(w.size()==3);
                    int a=num(w[1]),b=num(w[2]);
                    check(b%3==0 && a+b<=ni);
                    candidate=!key.empty() && size==b;
                    if(candidate){
                        string input;
                        for(auto& row:prev)input+=row+'\n';
                        for(int j=0;j<b;++j)input+=vt.at(idx.at(a+j))+'\n';
                        input.pop_back();
                        auto hash=sha(input);
                        for(string side:{"capt","fo","dial"}){
                            auto sig=dataSet.find(path+side);
                            if(sig==dataSet.end() || sig->second!=hash)continue;
                            check(!parts.count(side) && line.find('#')==string::npos);
                            string tri(line.substr(line.find_first_not_of(" \t"))),stock=tri;
                            if(key=="panel"){
                                check(words(previous).at(0)=="ATTR_manip_drag_axis");
                                stock=string(previous.substr(previous.find_first_not_of(" \t")))+"\n"+string(line);
                            }
                            parts[side]={stock,tri,a};
                        }
                    }
                }
                if(!candidate && !key.empty()){
                    prev.push_back(norm(w));if(prev.size()>history)prev.pop_front();
                }
            }
            previous=line;
        }
        check(!counts.empty() && !depth && vt.size()==nv && idx.size()==ni);
    }
    string expand(string s)const{
        // Only integer tokens in commands, counts and IDX rows are relocatable.
        string out;
        for(size_t i=0;i<s.size();){
            size_t j=s.find_first_not_of("0123456789",i);
            if(j==string::npos)j=s.size();
            if(j-i==7 && s[i]>='1' && s[i]<='3'){
                int base[]={0,nv,ni,parts.count("dial")?parts.at("dial").start:0};
                out+=to_string(base[s[i]-'0']+num(string_view(s).substr(i+1,6)));
            }else out.append(s,i,j-i);
            if(j<s.size())out+=s[j];
            i=j+1;
        }
        return out;
    }
    void insert(string& s,string key)const{
        check(first<last && last<s.size() && s[last]=='\n');
        s.insert(last,"\n"+expand(getText(key+"I")));
        s.insert(first,getText(key+"V")+"\n");
        once(s,counts,expand(getText(key+"C")));
    }
};
struct File {
    string rel,key,hash;
    Path path,bak;
    string old,next,original;
};
string patch(const File& f,const string& model){
    auto& key=f.key;
    string s=f.original;
    bool crlf=s.find("\r\n")!=string::npos;
    if(!f.hash.empty())check(sha(s)==f.hash);
    else check(s.find("calibra/efis/")==string::npos);
    if(crlf){
        string clean;
        clean.reserve(s.size());
        for(char c:s){
            if(c=='\n'){check(!clean.empty() && clean.back()=='\r');clean.pop_back();}
            clean+=c;
        }
        s.swap(clean);
    }
    bool full=f.hash.empty();
    Mesh mesh(s,f.rel,full?key:"");
    if(key=="knob"||key=="lamp"||key=="int4")mesh.insert(s,key);
    for(int i=0;i<(key=="lamp"?1:2);++i){
        string side=i?"fo":"capt",stock,tri;
        if(full){
            auto& p=mesh.parts.at(key=="lamp"?"dial":side);
            stock=p.stock;tri=p.tri;
        }else if(key=="toliss"){
            string ref=string("AirbusFBW/NDrange")+(i?"FO":"Capt");
            string replacement;
            for(size_t pos=0;(pos=s.find(ref,pos))!=string::npos;pos+=ref.size()){
                auto start=s.rfind('\n',pos)+1,end=s.find('\n',pos);
                auto w=words(string_view(s).substr(start,end-start));
                if(w.size()!=8 || w[0]!="ATTR_manip_drag_axis" || w[7]!=ref ||
                   !w[1].starts_with("rotate_") || end==string::npos)continue;
                if(stod(string(w[3]))!=0 || stod(string(w[4]))!=0 ||
                   stod(string(w[5]))!=0 || stod(string(w[6]))!=5)continue;
                auto t=end+1;
                if(words(string_view(s).substr(t,s.find('\n',t)-t)).at(0)=="ATTR_manip_wheel")
                    t=s.find('\n',t)+1;
                auto finish=s.find('\n',t);
                tri=s.substr(t,finish-t);
                check(stock.empty() && words(tri).at(0)=="TRIS");
                stock=s.substr(start,finish-start);
                char distance[64];
                sprintf_s(distance,"%.6f",2*stod(string(w[2])));
                replacement="# OANS EFIS cockpit-only "+model+"\nANIM_begin\nANIM_hide 0.5 1.5 calibra/efis/ready\n"+
                    stock+"\nANIM_end\nANIM_begin\nANIM_hide -0.5 0.5 calibra/efis/ready\nATTR_manip_drag_axis "+
                    string(w[1])+" "+distance+" 0 0 -5 5 calibra/efis/range_"+side+
                    "\nATTR_manip_wheel 1\n"+tri+"\nANIM_end";
            }
            once(s,stock,replacement);
            continue;
        }else{
            string token=string("ANIM_rotate_begin\t0\t0\t-1\tsim/cockpit2/EFIS/map_range")+(i?"_copilot\n":"\n");
            auto start=s.find(token),t=s.find("TRIS",start),end=s.find('\n',t);
            check(end!=string::npos);
            stock=s.substr(start,end-start);tri=s.substr(t,end-t);
        }
        string cmd=mesh.expand(getText(key+to_string(i)));
        subst(cmd,"@tri",tri);subst(cmd,"@stock",stock);
        once(s,stock,cmd);
    }
    Mesh validated(s);
    if(!crlf)return s;
    string out;
    out.reserve(s.size()+count(s.begin(),s.end(),'\n'));
    for(char c:s){if(c=='\n')out+='\r';out+=c;}
    return out;
}
string readFile(const Path& p){
    ifstream in(p,ios::binary|ios::ate);
    in.exceptions(ios::badbit|ios::failbit);
    streamoff length=in.tellg();
    check(length>0 && length<1024LL*1024*1024);
    string s((size_t)length,0);
    in.seekg(0);in.read(s.data(),s.size());
    return s;
}
void safePath(const Path& root,const Path& p){
    for(Path q=p;q!=root;q=q.parent_path()){
        check(!q.empty() && q!=q.parent_path());
        auto a=GetFileAttributesW(q.c_str());
        check(a==INVALID_FILE_ATTRIBUTES?GetLastError()==ERROR_FILE_NOT_FOUND:!(a&FILE_ATTRIBUTE_REPARSE_POINT));
    }
}
vector<File> profile(Path root,string& model){
    if(fs::is_regular_file(root/L"A330-200.acf") || fs::is_regular_file(root/L"A330.acf")){
        model=fs::is_regular_file(root/L"A330-200.acf")?"calibra-a332":"lr-a333";
        vector<File> result;
        for(string key:{"cockpit","int4","int5"})
            result.push_back({"objects/cockpit/A330_"+key+".obj",key,getText(key=="int5"?"int5hash":model+key)});
        return result;
    }
    for(string id:{"a320-std","a321","a339","a346"}){
        string rel=id=="a339"?"A330-900_cockpit_INN.obj":id=="a346"?"A340-600_cockpit_INN.obj":"cockpit_INN.obj";
        if(!fs::is_regular_file(root/rel))continue;
        safePath(root,root/rel);
        auto bytes=readFile(root/rel);
        if(sha(bytes)==getText(id)||bytes.find("# OANS EFIS cockpit-only "+id)!=string::npos){
            model=id;return {{rel,"toliss",getText(id)}};
        }
    }
    model="a320";
    return {{"cockpit_INN.obj","panel"},{"objects/knobs.obj","knob"},{"objects/lamps.obj","lamp"}};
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
wstring change(Path root,bool restore){
    offline();
    check(!root.empty());
    root=fs::canonical(root);
    bool acf=false;
    for(auto& e:fs::directory_iterator(root))
        if(e.is_regular_file() && !_wcsicmp(e.path().extension().c_str(),L".acf"))acf=true;
    if(!acf)throw wstring(tr(L"请选择直接包含 .acf 的文件夹。",L"Choose the folder containing the .acf file."));
    string model;
    auto files=profile(root,model);
    for(auto& f:files){
        f.path=root/f.rel;f.bak=f.path;f.bak+=L".oans_backup";
        safePath(root,f.path);safePath(root,f.bak);
        check(fs::is_regular_file(f.path));
        f.old=readFile(f.path);
        if(fs::exists(f.bak))f.original=readFile(f.bak);
        else{
            if(restore || f.old.find("calibra/efis/")!=string::npos)
                throw wstring(tr(L"缺少原版备份 ",L"Missing original backup "))+f.bak.filename().wstring();
            f.original=f.old;
        }
        f.next=patch(f,model);
        check(f.old==f.original || f.old==f.next);
        if(restore)f.next=f.original;
    }
    offline();
    for(auto& f:files){
        if(!restore && !fs::exists(f.bak))writeFile(f.bak,f.original,false);
        check(readFile(f.bak)==f.original);
    }
    vector<File*> changed;
    changed.reserve(files.size());
    try{
        for(auto& f:files){
            safePath(root,f.path);safePath(root,f.bak);
            check(readFile(f.path)==f.old && readFile(f.bak)==f.original);
            if(f.old==f.next)continue;
            writeFile(f.path,f.next,true);
            changed.push_back(&f);
            check(readFile(f.path)==f.next);
        }
    }catch(...){
        bool failed=false;
        for(auto it=changed.rbegin();it!=changed.rend();++it){
            try{
                auto& f=**it;
                safePath(root,f.path);
                check(readFile(f.path)==f.next);
                writeFile(f.path,f.old,true);
            }catch(...){failed=true;}
        }
        if(failed)throw wstring(tr(L"回滚未完成，请检查 .oans_backup。",L"Rollback incomplete. Check .oans_backup files."));
        throw;
    }
    return wstring(model.begin(),model.end());
}
HWND win,box,pick,install,restoreBtn,language,label,statusLine,supported;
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
    SetWindowTextW(install,tr(L"安装 ZOOM",L"Install ZOOM"));
    SetWindowTextW(restoreBtn,tr(L"恢复原版",L"Restore original"));
    SetWindowTextW(statusLine,tr(L"请先关闭 X-Plane。原文件将备份为 .oans_backup。",
        L"Close X-Plane first. Originals are saved as .oans_backup files."));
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
    for(auto h:{box,pick,install,restoreBtn,language})EnableWindow(h,enabled);
}
void start(bool restore){
    wchar_t path[32768]{};
    if(!GetWindowTextW(box,path,32768)){browse();return;}
    controls(false);
    SetWindowTextW(statusLine,tr(L"正在校验和处理机模文件…",L"Checking and processing aircraft files…"));
    worker=thread([folder=wstring(path),restore]{
        success=false;
        try{
            auto model=change(folder,restore);
            message=model+(restore?tr(L" 已恢复原版。",L" restored."):tr(L" 已安装 ZOOM。",L" ZOOM installed."));
            message+=tr(L" 请重新启动 X-Plane。",L" Restart X-Plane.");
            success=true;
        }catch(const wstring& e){message=e;}
        catch(...){message=tr(L"无法处理机模，请检查版本、目录和读写权限。",L"Check aircraft version, folder and file permissions.");}
        PostMessageW(win,done,0,0);
    });
}
LRESULT CALLBACK proc(HWND h,UINT msg,WPARAM wp,LPARAM lp){
    if(msg==WM_CTLCOLORSTATIC){
        SetBkColor((HDC)wp,GetSysColor(COLOR_WINDOW));
        return (LRESULT)GetSysColorBrush(COLOR_WINDOW);
    }
    if(msg==done){
        worker.join();controls(true);refresh();
        MessageBoxW(h,message.c_str(),L"OANS ZOOM",success?MB_ICONINFORMATION:MB_ICONERROR);
        return 0;
    }
    if(msg==WM_COMMAND && !worker.joinable()){
        switch(LOWORD(wp)){
        case 1:browse();break;
        case 2:start(false);break;
        case 3:start(true);break;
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
    restoreBtn=control(L"BUTTON",3,236,257,158,37);
    install=control(L"BUTTON",2,404,257,154,37,BS_DEFPUSHBUTTON);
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
