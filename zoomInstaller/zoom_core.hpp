#pragma once
#include "../src/aircraft/efis_attachments.hpp"
#include <string_view>
#include <stdexcept>
#include <filesystem>
#include <fstream>
#include <map>
#include <vector>
#include <deque>
#include <charconv>
#include <thread>
#include <algorithm>
#include <cstdio>
#include <cmath>
#include <utility>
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

string sha(const string& bytes);
void safePath(const Path& root,const Path& p);
void writeFile(const Path& path,const string& bytes,bool replace);
void offline();
bool isAcf(const Path& path);

void parseResources(const string& raw){
    auto size=raw.size();
    for(size_t i=0;i<size;){
        auto j=raw.find('\0',i), k=raw.find('\0',j+1);
        check(j<size && k<size);
        dataSet.emplace(raw.substr(i,j-i),raw.substr(j+1,k-j-1));
        i=k+1;
    }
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
constexpr string_view zoomBegin="# OANS_ZOOM_BEGIN_V1 ";
constexpr string_view zoomEnd="\n# OANS_ZOOM_END_V1";
bool hasTrackedZoom(const string& text){
    return text.find("# OANS_ZOOM_BEGIN_")!=string::npos || text.find("# OANS_ZOOM_END_")!=string::npos;
}
string encodeOriginal(string_view original){
    if(original.empty())return "-";
    constexpr string_view hex="0123456789ABCDEF";
    string encoded;
    encoded.reserve(original.size()*2);
    for(unsigned char c:original){encoded+=hex[c>>4];encoded+=hex[c&15];}
    return encoded;
}
string decodeOriginal(string_view encoded){
    if(encoded=="-")return {};
    constexpr string_view hex="0123456789ABCDEF";
    check(!encoded.empty() && encoded.size()%2==0);
    string original;
    original.reserve(encoded.size()/2);
    for(size_t i=0;i<encoded.size();i+=2){
        const auto hi=hex.find(encoded[i]),lo=hex.find(encoded[i+1]);
        check(hi!=string_view::npos && lo!=string_view::npos);
        original+=static_cast<char>(hi*16+lo);
    }
    return original;
}
// Store just the replaced commands and the checksum of each owned region.
string trackedEdit(string_view original,const string& replacement){
    const auto encoded=encodeOriginal(original);
    return string(zoomBegin)+sha(encoded+"\n"+replacement)+" "+encoded+"\n"+
        replacement+string(zoomEnd)+(original.empty()?"\n":"");
}
string normalizedLines(const string& text,bool crlf){
    if(!crlf)return text;
    string lf;
    lf.reserve(text.size());
    for(char c:text){
        if(c=='\n'){check(!lf.empty() && lf.back()=='\r');lf.pop_back();}
        lf+=c;
    }
    return lf;
}
string originalLineEndings(string text,bool crlf){
    if(!crlf)return text;
    string out;
    out.reserve(text.size()+count(text.begin(),text.end(),'\n'));
    for(char c:text){if(c=='\n')out+='\r';out+=c;}
    return out;
}
int num(string_view s){
    int v;
    auto r=from_chars(s.data(),s.data()+s.size(),v);
    check(r.ec==errc{} && r.ptr==s.data()+s.size() && v>=0 && v<100000000);
    return v;
}
double real(string_view s){
    size_t used=0;
    const double value=stod(string(s),&used);
    check(used==s.size() && std::isfinite(value));
    return value;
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
    void insert(string& s,const string& key,bool tracked)const{
        check(first<last && last<s.size() && s[last]=='\n');
        const auto indices=expand(getText(key+"I"));
        const auto& vertices=getText(key+"V");
        const auto newCounts=expand(getText(key+"C"));
        if(tracked){
            s.insert(last+1,trackedEdit({},indices));
            s.insert(first,trackedEdit({},vertices));
            once(s,counts,trackedEdit(counts,newCounts));
        }else{
            s.insert(last,"\n"+indices);
            s.insert(first,vertices+"\n");
            once(s,counts,newCounts);
        }
    }
};
bool hasZoom(const string& obj){
    return hasTrackedZoom(obj) || obj.find("calibra/efis/")!=string::npos ||
        obj.find("# OANS EFIS cockpit-only ")!=string::npos;
}
string removeTrackedZoom(string obj,const string& key){
    size_t pos=0;
    int removed=0;
    while((pos=obj.find(zoomBegin,pos))!=string::npos){
        const auto lineStart=pos==0?0:obj.rfind('\n',pos-1)+1;
        check(obj.find_first_not_of(" \t",lineStart)==pos);
        const auto checksum=pos+zoomBegin.size();
        const auto headerNewline=obj.find('\n',checksum);
        check(headerNewline!=string::npos && headerNewline>checksum+65 && obj[checksum+64]==' ');
        const bool crlf=obj[headerNewline-1]=='\r';
        const auto headerEnd=headerNewline-crlf;
        const auto bodyStart=headerNewline+1;
        const auto bodyEnd=obj.find(zoomEnd,bodyStart);
        check(headerEnd>checksum+65 && bodyEnd>bodyStart && bodyEnd!=string::npos &&
              obj.find(zoomBegin,bodyStart)>bodyEnd && (obj[bodyEnd-1]=='\r')==crlf);
        const auto encoded=obj.substr(checksum+65,headerEnd-checksum-65);
        const auto body=normalizedLines(obj.substr(bodyStart,bodyEnd-bodyStart-crlf),crlf);
        check(obj.compare(checksum,64,sha(encoded+"\n"+body))==0);
        const auto original=originalLineEndings(decodeOriginal(encoded),crlf);
        auto end=bodyEnd+zoomEnd.size();
        const auto newline=end+(end<obj.size() && obj[end]=='\r');
        check(end==obj.size() || (newline<obj.size() && obj[newline]=='\n'));
        if(original.empty()){
            check(end<obj.size());
            end=newline+1; // This edit inserted complete lines, including their final newline.
        }
        obj.replace(pos,end-pos,original);
        pos+=original.size();
        ++removed;
    }
    const bool geometry=key=="knob" || key=="lamp" || key=="int4";
    check(removed==(key=="lamp"?1:2)+(geometry?3:0) && !hasZoom(obj));
    Mesh validated(obj);
    return obj;
}
struct File {
    Path rel;
    string key;
    Path path,bak;
    string old,next,original,backup;
    bool tracked=false;
};
enum class Operation { add, remove, restoreBackup };
const wchar_t* completed(Operation operation){
    switch(operation){
    case Operation::add: return tr(L" 已添加 OANS 模型。",L" OANS model added.");
    case Operation::remove: return tr(L" 已删除 OANS 模型。",L" OANS model removed.");
    case Operation::restoreBackup: return tr(L" 已还原备份。",L" Backup restored.");
    }
    return L"";
}
const wchar_t* restoreWarning(){
    return tr(L"还原会用 .oans_backup 覆盖对应的 OBJ 文件。备份之后的 HUD 等改动可能丢失。",
              L"Restoring replaces the affected OBJ files with .oans_backup copies. Later changes such as HUD edits may be lost.");
}
const char* signatureName(const string& key){
    if(key=="panel")return "cockpit_INN.obj";
    if(key=="knob")return "objects/knobs.obj";
    return "objects/lamps.obj";
}
struct ObjLine {
    size_t start,end;
    vector<string_view> args;
};
ObjLine nextCommand(const string& text,size_t pos){
    while(pos<text.size()){
        auto end=text.find('\n',pos);
        if(end==string::npos)end=text.size();
        auto args=words(string_view(text).substr(pos,end-pos));
        if(!args.empty())return {pos,end,std::move(args)};
        pos=end+1;
    }
    return {text.size(),text.size(),{}};
}
bool command(const ObjLine& row,string_view op){
    return !row.args.empty() && row.args.front()==op;
}
// A330 templates reuse the original knob transform and assume six 45-degree stock positions.
Part a330Range(const string& text,const string& key,const string& ref){
    Part result{};
    for(auto row=nextCommand(text,0);!row.args.empty();row=nextCommand(text,row.end+1)){
        if(!command(row,"ANIM_rotate_begin") || row.args.back()!=ref)continue;
        check(result.stock.empty() && row.args.size()==5);
        check(real(row.args[1])==0 && real(row.args[2])==0 && real(row.args[3])==-1);
        auto end=row;
        for(int step=0;step<=5;++step){
            end=nextCommand(text,end.end+1);
            check(command(end,"ANIM_rotate_key") && end.args.size()==3 &&
                  real(end.args[1])==step && std::abs(real(end.args[2])+45*step)<0.5);
        }
        end=nextCommand(text,end.end+1);
        check(command(end,"ANIM_rotate_end"));
        end=nextCommand(text,end.end+1);
        if(key=="cockpit"){
            check(command(end,"ATTR_manip_axis_knob") && end.args.size()>=7 && end.args[6]==ref &&
                  real(end.args[2])==0 && real(end.args[3])==5);
            end=nextCommand(text,end.end+1);
        }
        if(command(end,"ATTR_light_level"))end=nextCommand(text,end.end+1);
        check(command(end,"TRIS") && end.args.size()==3 && num(end.args[2])>0 &&
              command(nextCommand(text,end.end+1),"ANIM_end"));
        const size_t start=row.args[0].data()-text.data();
        const size_t tri=end.args[0].data()-text.data();
        result={text.substr(start,end.end-start),text.substr(tri,end.end-tri),0};
    }
    check(!result.stock.empty());
    return result;
}
enum class PatchFormat { tracked, unmarked, calibraLegacy, previousLamp };
string patch(const File& f,const string& model,PatchFormat format){
    const bool tracked=format==PatchFormat::tracked;
    string key=f.key;
    if(tracked && (model=="lr-a333" || model=="calibra-a332") && (key=="int4" || key=="cockpit"))
        key=key=="int4"?"a330_int4":"a332_cockpit";
    else if(format!=PatchFormat::calibraLegacy && model=="calibra-a332" && (key=="int4" || key=="cockpit"))
        key="a332_"+key;
    check(!hasZoom(f.original));
    const bool crlf=f.original.find("\r\n")!=string::npos;
    auto s=normalizedLines(f.original,crlf);
    bool full=key=="panel" || key=="knob" || key=="lamp";
    Mesh mesh(s,full?signatureName(key):"",full?key:"");
    if(key=="knob"||key=="lamp"||f.key=="int4")mesh.insert(s,key,tracked);
    for(int i=0;i<(key=="lamp"?1:2);++i){
        string side=i?"fo":"capt",stock,tri;
        if(full){
            auto& p=mesh.parts.at(key=="lamp"?"dial":side);
            stock=p.stock;tri=p.tri;
        }else if(key=="toliss"){
            string ref=string("AirbusFBW/NDrange")+(i?"FO":"Capt");
            string replacement;
            for(auto row=nextCommand(s,0);!row.args.empty();row=nextCommand(s,row.end+1)){
                const auto& w=row.args;
                if(!command(row,"ATTR_manip_drag_axis") || w.size()<8 || w[7]!=ref ||
                   !w[1].starts_with("rotate_"))continue;
                if(real(w[3])!=0 || real(w[4])!=0 || real(w[5])!=0 || real(w[6])!=5)continue;
                auto target=nextCommand(s,row.end+1);
                if(command(target,"ATTR_manip_wheel"))target=nextCommand(s,target.end+1);
                check(stock.empty() && command(target,"TRIS") && target.args.size()==3 && num(target.args[2])>0);
                tri=s.substr(target.start,target.end-target.start);
                stock=s.substr(row.start,target.end-row.start);
                const auto sweep=2*real(w[2]);
                check(std::isfinite(sweep) && sweep!=0);
                char distance[64];
                const auto length=snprintf(distance,sizeof(distance),"%.6f",sweep);
                check(length>0 && size_t(length)<sizeof(distance));
                replacement="# OANS EFIS cockpit-only "+model+"\nANIM_begin\nANIM_hide 0.5 1.5 calibra/efis/ready\n"+
                    stock+"\nANIM_end\nANIM_begin\nANIM_hide -0.5 0.5 calibra/efis/ready\nATTR_manip_drag_axis "+
                    string(w[1])+" "+distance+" 0 0 -5 5 calibra/efis/range_"+side+
                    "\nATTR_manip_wheel 1\n"+tri+"\nANIM_end";
            }
            once(s,stock,tracked?trackedEdit(stock,replacement):replacement);
            continue;
        }else{
            const auto target=a330Range(s,f.key,string("sim/cockpit2/EFIS/map_range")+(i?"_copilot":""));
            stock=target.stock;tri=target.tri;
        }
        string cmd=mesh.expand(getText(format==PatchFormat::previousLamp ? "lampPrevious0" : key+to_string(i)));
        subst(cmd,"@tri",tri);subst(cmd,"@stock",stock);
        once(s,stock,tracked?trackedEdit(stock,cmd):cmd);
    }
    Mesh validated(s);
    return originalLineEndings(std::move(s),crlf);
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
vector<File> profile(const Path& root,string& model){
    using namespace oans::efis_zoom;
    bool foundAcf=false;
    vector<File> selected;
    for(const auto& entry:fs::directory_iterator(root)){
        if(!entry.is_regular_file() || !isAcf(entry.path()))continue;
        foundAcf=true;
        safePath(root,entry.path());
        const auto acf=read_attachments(entry.path());
        const auto type=lower_ascii(acf.icao);
        const auto name=lower_ascii(acf.name);
        const auto author=lower_ascii(acf.author);
        string id;
        vector<File> files;
        if(type=="a333" || (type=="a332" && author.find("calibra")!=string::npos)){
            id=type=="a333"?"lr-a333":"calibra-a332";
            auto cockpit=acf.find("a330_cockpit.obj");
            if(cockpit.empty())continue; // The AI ACF has no flight-deck attachment.
            files={{cockpit,"cockpit"},{acf.find("a330_int4.obj"),"int4"},{acf.find("a330_int5.obj"),"int5"}};
            check(!files[1].rel.empty() && !files[2].rel.empty());
        }else if(name.find("toliss")!=string::npos || author.find("gliding kiwi")!=string::npos ||
                 author.find("glidingkiwi")!=string::npos){
            if(type=="a320" || type=="a20n")id="a320-std";
            else if(type=="a321" || type=="a21n")id="a321";
            else if(type=="a339" || type=="a346")id=type;
            else continue;
            auto filename=id=="a339"?"a330-900_cockpit_inn.obj":id=="a346"?"a340-600_cockpit_inn.obj":"cockpit_inn.obj";
            auto cockpit=acf.find(filename);
            check(!cockpit.empty());
            files={{cockpit,"toliss"}};
            if(id=="a320-std"){
                files.push_back({acf.find("knobs.obj"),"knob"});
                files.push_back({acf.find("lamps.obj"),"lamp"});
            }
        }else continue;
        if(selected.empty()){
            model=id;
            selected=std::move(files);
        }else{
            check(model==id && selected.size()==files.size());
            for(size_t i=0;i<files.size();++i)check(selected[i].rel==files[i].rel);
        }
    }
    if(!foundAcf)throw wstring(tr(L"请选择直接包含 .acf 的文件夹。",L"Choose the folder containing the .acf file."));
    check(!selected.empty());
    return selected;
}
void readCurrentObj(const Path& root,File& f,bool allowMissing=false){
    f.path=root/f.rel;
    f.bak=f.path;
    f.bak+=".oans_backup";
    safePath(root,f.path);
    if(allowMissing && !fs::exists(f.path))return;
    check(fs::is_regular_file(f.path));
    f.old=readFile(f.path);
}
wstring missingBackup(const File& f){
    return wstring(tr(L"缺少 OANS 备份：",L"Missing OANS backup: "))+f.bak.filename().wstring();
}
void loadObj(const Path& root,File& f,Operation operation){
    readCurrentObj(root,f);
    f.tracked=hasTrackedZoom(f.old);
    if(f.tracked){
        try{
            f.original=removeTrackedZoom(f.old,f.key);
        }catch(const wstring&){
            throw wstring(tr(L"OANS 标记、区块内容或网格数据不匹配，无法安全删除。\n",
                             L"The OANS markers, block contents, or mesh data do not match.\n"))+
                f.path.filename().wstring();
        }
    }else if(hasZoom(f.old)){
        if(operation==Operation::remove)
            throw wstring(tr(L"这个 OBJ 使用旧版 OANS 补丁，没有可单独删除的标记：",
                             L"This OBJ has a legacy OANS patch without removal markers: "))+f.path.filename().wstring();
        safePath(root,f.bak);
        if(!fs::is_regular_file(f.bak))throw missingBackup(f);
        f.backup=readFile(f.bak);
        f.original=f.backup;
    }else{
        f.original=f.old;
    }
}
bool usesFullA320(const Path& root,vector<File>& files,Operation operation){
    auto& panel=files.front();
    const bool cockpitOnly=panel.old.find("# OANS EFIS cockpit-only ")!=string::npos;
    bool installed=!cockpitOnly && hasZoom(panel.old);
    for(size_t i=1;i<files.size();++i){
        auto& f=files[i];
        if(!f.rel.empty() && fs::is_regular_file(root/f.rel)){
            loadObj(root,f,operation);
            installed=installed || hasZoom(f.old);
        }
    }
    if(cockpitOnly){
        check(!installed);
        return false;
    }
    if(operation==Operation::remove || installed){
        if(installed)panel.key="panel";
        return installed;
    }
    const Mesh clicks(panel.original,signatureName("panel"),"panel");
    bool matches=clicks.parts.count("capt") && clicks.parts.count("fo");
    for(size_t i=1;i<files.size() && matches;++i){
        const auto& f=files[i];
        if(f.original.empty()){
            matches=false;
            break;
        }
        const Mesh mesh(f.original,signatureName(f.key),f.key);
        matches=f.key=="knob"?mesh.parts.count("capt") && mesh.parts.count("fo"):mesh.parts.count("dial")!=0;
    }
    if(matches)panel.key="panel";
    return matches;
}
void planBackupRestore(const Path& root,vector<File>& files){
    bool foundBackup=false;
    for(auto& f:files){
        if(f.rel.empty())continue;
        if(f.path.empty())readCurrentObj(root,f,true);
        f.next=f.old;
        safePath(root,f.bak);
        if(!fs::exists(f.bak)){
            if(hasZoom(f.old))throw missingBackup(f);
            continue;
        }
        f.backup=readFile(f.bak);
        if(hasZoom(f.backup))
            throw wstring(tr(L"备份仍包含 OANS 补丁：",L"The backup still contains an OANS patch: "))+
                f.bak.filename().wstring();
        Mesh validated(f.backup);
        f.next=f.backup;
        foundBackup=true;
    }
    if(!foundBackup)throw wstring(tr(L"这个机模没有可还原的 .oans_backup。",L"This aircraft has no .oans_backup files to restore."));
}
wstring change(Path root,Operation operation){
    offline();
    check(!root.empty());
    root=fs::canonical(root);
    string model;
    auto files=profile(root,model);
    if(operation==Operation::restoreBackup){
        readCurrentObj(root,files.front(),true);
        if(model=="a320-std" && files.front().old.find("# OANS EFIS cockpit-only ")!=string::npos)
            files.resize(1);
        planBackupRestore(root,files);
    }else{
        loadObj(root,files.front(),operation);
        if(model=="a320-std"){
            if(usesFullA320(root,files,operation))model="a320";
            else files.resize(1);
        }else{
            for(size_t i=1;i<files.size();++i)loadObj(root,files[i],operation);
        }
        for(auto& f:files){
            if(!f.backup.empty()){
                check(f.old==patch(f,model,PatchFormat::unmarked) ||
                      (f.key=="lamp" && f.old==patch(f,model,PatchFormat::previousLamp)) ||
                      (model=="calibra-a332" && f.key=="int4" && sha(f.old)==getText("a332RotatedZoom") &&
                       sha(f.original)==getText("a332RotatedOriginal")) ||
                      (model=="calibra-a332" && f.old==patch(f,model,PatchFormat::calibraLegacy)));
            }
            if(operation==Operation::remove)f.next=f.original;
            else if(f.tracked && f.key!="lamp" && model!="lr-a333" && model!="calibra-a332")f.next=f.old;
            else{
                f.next=patch(f,model,PatchFormat::tracked);
                check(removeTrackedZoom(f.next,f.key)==f.original);
            }
        }
    }
    offline();
    if(operation==Operation::add){
        for(auto& f:files){
            if(f.old==f.next || !f.backup.empty())continue;
            safePath(root,f.path);safePath(root,f.bak);
            check(readFile(f.path)==f.old);
            if(!fs::exists(f.bak)){
                writeFile(f.bak,f.original,false);
                f.backup=f.original;
            }else check(fs::is_regular_file(f.bak));
        }
    }
    vector<File*> changed;
    changed.reserve(files.size());
    try{
        for(auto& f:files){
            if(f.old==f.next)continue;
            safePath(root,f.path);
            if(!f.backup.empty()){
                safePath(root,f.bak);
                check(readFile(f.bak)==f.backup);
            }
            const bool existed=!f.old.empty();
            check(existed?readFile(f.path)==f.old:!fs::exists(f.path));
            writeFile(f.path,f.next,existed);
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
                if(f.old.empty())check(fs::remove(f.path));
                else writeFile(f.path,f.old,true);
            }catch(...){failed=true;}
        }
        if(failed)throw wstring(tr(L"回滚未完成，请检查机模 OBJ 文件。",L"Rollback incomplete. Check the aircraft OBJ files."));
        throw;
    }
    return wstring(model.begin(),model.end());
}
