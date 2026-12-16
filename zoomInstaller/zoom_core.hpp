#pragma once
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
                snprintf(distance,sizeof(distance),"%.6f",2*stod(string(w[2])));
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
vector<File> profile(Path root,string& model){
    if(fs::is_regular_file(root/"A330-200.acf") || fs::is_regular_file(root/"A330.acf")){
        model=fs::is_regular_file(root/"A330-200.acf")?"calibra-a332":"lr-a333";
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
wstring change(Path root,bool restore){
    offline();
    check(!root.empty());
    root=fs::canonical(root);
    bool acf=false;
    for(auto& e:fs::directory_iterator(root))
        if(e.is_regular_file() && isAcf(e.path()))acf=true;
    if(!acf)throw wstring(tr(L"请选择直接包含 .acf 的文件夹。",L"Choose the folder containing the .acf file."));
    string model;
    auto files=profile(root,model);
    for(auto& f:files){
        f.path=root/f.rel;f.bak=f.path;f.bak+=".oans_backup";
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
