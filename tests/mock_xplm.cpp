// Test-only XPLM stand-in. Never install this DLL into X-Plane.
#ifndef XPLM400
#define XPLM400 1
#endif
#include <XPLMPlugin.h>
#include <XPLMProcessing.h>
#include <XPLMDataAccess.h>
#include <XPLMDisplay.h>
#include <XPLMGraphics.h>
#include <XPLMMenus.h>
#include <XPLMPlanes.h>
#include <XPLMUtilities.h>
#include <algorithm>
#include <cstring>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>
#ifdef OANS_PREVIEW_GL
#include <windows.h>
#include <GL/gl.h>
#endif

struct Data {std::string name;XPLMGetDataf_f read=nullptr;XPLMSetDataf_f write=nullptr;void *reader=nullptr,*writer=nullptr;std::vector<double> values{0};int type=xplmType_Double;std::string bytes;};
struct Win {XPLMCreateWindow_t params;std::string title;};
struct Command {std::string name;XPLMCommandCallback_f handler=nullptr;void* data=nullptr;};
std::map<std::string,Data> data;
std::map<std::string,Command> commands;
std::vector<Win*> windows;
Win* focused=nullptr;
std::string* window_text=nullptr;
std::vector<std::pair<std::string,void*>> menu_items;
XPLMMenuHandler_f menu_handler=nullptr;
std::vector<XPLMMenuID> item_menus;
std::vector<int> item_local_indices;
std::vector<XPLMMenuCheck> item_checks;
std::vector<bool> item_enabled;
std::map<XPLMMenuID,int> menu_sizes;
std::intptr_t next_menu=2;
XPLMFlightLoop_f loop=nullptr;XPLMDrawCallback_f draw=nullptr;
std::string plugin_path,system_path,model_path;
int setter_count=0,command_handlers=0;float elapsed=0;
bool fms_enabled=false;
bool aircraft_provider_available=true;
bool toliss_signatures_available=true;
bool toliss_taxi_controls=false;
bool park_release_enabled=true;
int park_release_frames=-1;
std::string aircraft_ui_name="Unbranded A320";
std::string aircraft_icao="A20N";
Data aircraft_identity{"toliss_airbus/pfdoutputs/general/fd_configuration"};
std::vector<Data*> registered_datarefs() {
    std::vector<Data*> refs;
    for(auto& entry:data) {
        if(!aircraft_provider_available&&entry.first.rfind("AirbusFBW/",0)==0)continue;
        if(!toliss_signatures_available&&entry.first.rfind("toliss_airbus/",0)==0)continue;
        refs.push_back(&entry.second);
    }
    if(toliss_signatures_available)refs.push_back(&aircraft_identity);
    return refs;
}
std::string fms_page="IDENT",fms_origin="ZUCK02L",fms_destination="ZUUU02L",fms_alternate="ZALT";
int lr_fpln_presses=0,lr_fpln_pair=0;
float lr_first_press=0;
bool lr_fpln_spacing_ok=true;
void fms_init_screen(int unit,const std::string& origin,const std::string& destination,const std::string& alternate) {
    const auto prefix="AirbusFBW/MCDU"+std::to_string(unit);
    for(auto& d:data)if(d.first.rfind(prefix,0)==0){d.second.type=xplmType_Data;d.second.bytes.clear();}
    auto put=[&](const std::string& field,const std::string& value) {
        auto& d=data[prefix+field];d.name=prefix+field;d.type=xplmType_Data;d.bytes=value;
    };
    put("titlew","INIT");put("label1w"," CO RTE        FROM/TO");put("label2w","ALTN/CO RTE");
    put("cont1b",std::string(15,' ')+origin+"/"+destination);put("cont2b",alternate+"/----------");
    if(unit==2)fms_page="INIT";
}
void fms_screen(const std::string& page) {
    fms_page=page;
    for(auto& d:data)if(d.first.rfind("AirbusFBW/MCDU2",0)==0){d.second.type=xplmType_Data;d.second.bytes.clear();}
    auto put=[](const std::string& field,const std::string& value) {
        auto name="AirbusFBW/MCDU2"+field;auto& d=data[name];d.name=name;d.type=xplmType_Data;d.bytes=value;
    };
    if(page=="IDENT"){put("titlew","A320-251N");put("label2w","ACTIVE NAV DATA BASE");put("label3w","SECOND NAV DATA BASE");}
    if(page=="DIR")put("titlew","DIR TO");
    if(page=="INIT")fms_init_screen(2,fms_origin.substr(0,4),fms_destination.substr(0,4),fms_alternate);
    if(page=="PERF")put("titlew","TAKE OFF");
    if(page=="PROG")put("titlew","A320 PROG");
    if(page=="ATC")put("titlew","ATSU DATALINK");
    if(page=="RADNAV")put("titlew","RADIO NAV");
    if(page=="MENU")put("titlew","MCDU MENU");
    if(page=="SEC")put("titlew","SEC INDEX");
    if(page=="SUBPAGE")put("titlew","UNRECOGNIZED SUBPAGE");
    if(page=="DATA"){put("titlew","DATA INDEX");put("stitlew","1/2");put("cont4w","<A/C STATUS");}
    if(page=="FUEL") {
        put("titlew","FUEL PRED");put("cont1g",fms_destination.substr(0,4)+" 0000 0.0");
        put("cont2g",fms_alternate+" 0000 0.0");
    }
    if(page=="FPLN"){
        put("stitlew","FROM         CQH5482");put("cont1g",fms_origin);put("label6w","DEST TIME DIST EFOB");put("cont6w",fms_destination+" 0038 213 11.4");
    }
    // Independent LR provider: standard 16-row text with no FROM label.
    for(int i=0;i<16;++i) {
        const auto name="sim/cockpit2/radios/indicators/fms_cdu2_text_line"+std::to_string(i);
        auto& d=data[name];d.name=name;d.type=xplmType_Data;d.bytes.clear();
        if(i==0)d.bytes=data["AirbusFBW/MCDU2titlew"].bytes;
        else if(i<=12)d.bytes=data["AirbusFBW/MCDU2"+std::string(i%2?"label":"cont")+std::to_string((i+1)/2)+"w"].bytes;
        if(i==2&&(page=="FPLN"||page=="FUEL"))d.bytes=data["AirbusFBW/MCDU2cont1g"].bytes;
        if(i==4&&page=="FUEL")d.bytes=data["AirbusFBW/MCDU2cont2g"].bytes;
        if(i==13)d.bytes="                      ↑↓";
        if(i==0&&page=="DATA")d.bytes="DATA INDEX 1/2 ←→";
    }
    // LR projection can create absent fields; screen providers expose byte DataRefs.
    for(auto& d:data)if(d.first.rfind("AirbusFBW/MCDU2",0)==0)d.second.type=xplmType_Data;
}
void fms_command(const std::string& name) {
    if(park_release_enabled&&name=="toliss_airbus/park_brake_release")park_release_frames=2;
    if(park_release_enabled&&name=="laminar/B738/push_button/park_brake_on_off")
        XPLMSetDataf(XPLMFindDataRef("laminar/B738/parking_brake_pos"),0);
    if(park_release_enabled&&name=="sim/flight_controls/park_brake_release") {
        XPLMSetDataf(XPLMFindDataRef("sim/flightmodel/controls/parkbrake"),0);
        XPLMSetDatai(XPLMFindDataRef("sim/cockpit2/controls/park_brake_valve"),0);
    }
    if(!fms_enabled)return;
    if(name.rfind("sim/FMS2/",0)==0) {
        if(name=="sim/FMS2/fpln") {
            ++lr_fpln_presses;
            if(lr_fpln_pair++==0){lr_first_press=elapsed;fms_screen("SUBPAGE");}
            else {lr_fpln_spacing_ok&=elapsed-lr_first_press>=.24f;lr_fpln_pair=0;fms_screen("FPLN");}
        } else {
            lr_fpln_pair=0;
            if(name=="sim/FMS2/dir_intc")fms_screen("DIR");
            if(name=="sim/FMS2/data")fms_screen("DATA");
            if(name=="sim/FMS2/fuel_pred")fms_screen("FUEL");
            if(name=="sim/FMS2/ls_4l"&&fms_page=="DATA")fms_screen("IDENT");
        }
        return;
    }
    if(name=="AirbusFBW/MCDU1Init")fms_init_screen(1,fms_origin.substr(0,4),fms_destination.substr(0,4),fms_alternate);
    if(name=="AirbusFBW/MCDU2DirTo")fms_screen("DIR");
    if(name=="AirbusFBW/MCDU2Fpln")fms_screen("FPLN");
    if(name=="AirbusFBW/MCDU2Data")fms_screen("DATA");
    if(name=="AirbusFBW/MCDU2FuelPred")fms_screen("FUEL");
    if(name=="AirbusFBW/MCDU2Init")fms_screen("INIT");
    if(name=="AirbusFBW/MCDU2Perf")fms_screen("PERF");
    if(name=="AirbusFBW/MCDU2Prog")fms_screen("PROG");
    if(name=="AirbusFBW/MCDU2ATC")fms_screen("ATC");
    if(name=="AirbusFBW/MCDU2RadNav")fms_screen("RADNAV");
    if(name=="AirbusFBW/MCDU2Menu")fms_screen("MENU");
    if(name=="AirbusFBW/MCDU2SecFpln")fms_screen("SEC");
    if(name=="AirbusFBW/MCDU2Airport")fms_screen("FPLN");
    if(name=="AirbusFBW/MCDU2LSK4L"&&fms_page=="DATA")fms_screen("IDENT");
}
extern "C" {
static void (*disable_callback)()=nullptr;
__declspec(dllexport) void MockSetDisableCallback(void (*callback)()) {disable_callback=callback;}
void XPLMDisablePlugin(XPLMPluginID) {if(disable_callback)disable_callback();}
__declspec(dllexport) void MockAircraftProvider(int available) {aircraft_provider_available=toliss_signatures_available=available!=0;}
__declspec(dllexport) void MockTolissSignatures(int available) {toliss_signatures_available=available!=0;}
__declspec(dllexport) void MockTolissTaxiControls() {toliss_taxi_controls=true;}
__declspec(dllexport) void MockInhibitParkingRelease() {park_release_enabled=false;}
__declspec(dllexport) void MockAircraftUiName(const char* name) {aircraft_ui_name=name;}
__declspec(dllexport) void MockAircraftIcao(const char* icao) {aircraft_icao=icao;}
__declspec(dllexport) void MockTolissDataRefName(const char* name) {aircraft_identity.name=name;}
__declspec(dllexport) void MockConfigure(const char* plugin,const char* root,const char* model) {plugin_path=plugin;system_path=root;model_path=model;}
__declspec(dllexport) void MockSet(const char* name,int i,double v) {
    // Fixtures can configure cold aircraft providers before the plugin binds them.
    XPLMFindDataRef(name);
    auto& d=data.at(name);if(d.write){d.write(d.writer,float(v));return;}if(i>=static_cast<int>(d.values.size()))d.values.resize(i+1);d.values[i]=v;
}
__declspec(dllexport) void MockSetData(const char* name,const char* value) {
    auto& d=data[name];d.name=name;d.type=xplmType_Data;d.bytes=value;
}
__declspec(dllexport) double MockGet(const char* name,int i) {auto& d=data.at(name);return d.read?d.read(d.reader):d.values.at(i);}
__declspec(dllexport) int MockSetters() {return setter_count;}
__declspec(dllexport) void MockAdvance(float dt) {
    elapsed+=dt;
    if(park_release_frames>0&&--park_release_frames==0)
        XPLMSetDatai(XPLMFindDataRef("AirbusFBW/ParkBrake"),0);
    if(loop)loop(dt,dt,1,nullptr);
}
__declspec(dllexport) void MockClick(int x,int y) {if(!windows.empty()) {windows[0]->params.handleMouseClickFunc(windows[0],x,y,xplm_MouseDown,nullptr);windows[0]->params.handleMouseClickFunc(windows[0],x,y,xplm_MouseUp,nullptr);}}
__declspec(dllexport) int MockPointer(int win,int action,int x,int y,int right) {
    auto* w=windows.at(win);auto cb=right?w->params.handleRightClickFunc:w->params.handleMouseClickFunc;
    return cb(w,x,y,static_cast<XPLMMouseStatus>(action),nullptr);
}
__declspec(dllexport) void MockProject() {if(windows.size()>1)windows[1]->params.drawWindowFunc(windows[1],nullptr);}
__declspec(dllexport) int MockWheel(int win,int x,int y,int clicks) {auto* w=windows.at(win);return w->params.handleMouseWheelFunc(w,x,y,0,clicks,nullptr);}
__declspec(dllexport) int MockCursor(int win,int x,int y) {auto* w=windows.at(win);return w->params.handleCursorFunc(w,x,y,nullptr);}
__declspec(dllexport) void MockKey(int key) {if(focused)focused->params.handleKeyFunc(focused,static_cast<char>(key),xplm_DownFlag,0,nullptr,0);}
__declspec(dllexport) void MockKeyFlags(int key,int flags,int vk) {if(focused)focused->params.handleKeyFunc(focused,static_cast<char>(key),static_cast<XPLMKeyFlags>(flags|xplm_DownFlag),static_cast<char>(vk),nullptr,0);}
__declspec(dllexport) int MockFocus() {auto i=std::find(windows.begin(),windows.end(),focused);return i==windows.end()?-1:static_cast<int>(i-windows.begin());}
__declspec(dllexport) const char* MockWindowTitle(int i) {return windows.at(i)->title.c_str();}
__declspec(dllexport) int MockVisibleWindow(const char* title) {
    for(size_t i=0;i<windows.size();++i)
        if(windows[i]->params.visible&&windows[i]->title.rfind(title,0)==0)return static_cast<int>(i);
    return -1;
}
__declspec(dllexport) const char* MockWindowText(int i) {
    static std::string text;text.clear();window_text=&text;
    auto* w=windows.at(i);w->params.drawWindowFunc(w,nullptr);
    window_text=nullptr;return text.c_str();
}
__declspec(dllexport) void MockCommand(const char* name) {auto& c=commands.at(name);if(c.handler)c.handler(&c,xplm_CommandBegin,c.data);fms_command(name);}
__declspec(dllexport) void MockInitFms() {fms_enabled=true;fms_screen("IDENT");}
__declspec(dllexport) void MockFmsInit(int unit,const char* origin,const char* destination,const char* alternate) {fms_init_screen(unit,origin,destination,alternate);}
__declspec(dllexport) void MockFmsPlan(const char* origin,const char* dest) {fms_origin=origin;fms_destination=dest;fms_screen(fms_page);}
__declspec(dllexport) void MockFmsAlternate(const char* alternate) {fms_alternate=alternate;fms_screen(fms_page);}
__declspec(dllexport) const char* MockFmsPage() {return fms_page.c_str();}
__declspec(dllexport) void MockLrFms() {
    fms_enabled=true;lr_fpln_presses=lr_fpln_pair=0;lr_fpln_spacing_ok=true;
    fms_origin="ZUUU02L";fms_destination="ZBAA01";fms_alternate="ZBAD";fms_screen("IDENT");
}
__declspec(dllexport) int MockLrFplnPresses() {return lr_fpln_spacing_ok?lr_fpln_presses:-1;}
__declspec(dllexport) int MockCommandObservers(const char* prefix) {
    int count=0;
    for(const auto& entry:commands)if(entry.second.handler&&entry.first.rfind(prefix,0)==0)++count;
    return count;
}
__declspec(dllexport) void MockFmsSubpage() {fms_screen("SUBPAGE");}
__declspec(dllexport) int MockResources() {return static_cast<int>(windows.size())+command_handlers+(loop?1:0)+(draw?1:0);}
__declspec(dllexport) int MockMenuItems() {return static_cast<int>(menu_items.size());}
__declspec(dllexport) const char* MockMenuLabel(int i) {return menu_items.at(i).first.c_str();}
__declspec(dllexport) int MockMenuChecked(int i) {return item_checks.at(i)==xplm_Menu_Checked;}
__declspec(dllexport) int MockMenuEnabled(int i) {return item_enabled.at(i);}
__declspec(dllexport) void MockDispatchMenuItem(int i) {if(menu_handler)menu_handler(nullptr,menu_items.at(i).second);}
__declspec(dllexport) void MockMenuClick(int i) {if(item_enabled.at(i))MockDispatchMenuItem(i);}
__declspec(dllexport) void MockWindowRect(int i,int* l,int* t,int* r,int* b) {auto& w=windows.at(i)->params;*l=w.left;*t=w.top;*r=w.right;*b=w.bottom;}
__declspec(dllexport) void MockHideWindow(int i) {windows.at(i)->params.visible=0;}

XPLMDataRef XPLMRegisterDataAccessor(const char* name,XPLMDataTypeID type,int writable,
    XPLMGetDatai_f,XPLMSetDatai_f,XPLMGetDataf_f read,XPLMSetDataf_f write,
    XPLMGetDatad_f,XPLMSetDatad_f,XPLMGetDatavi_f,XPLMSetDatavi_f,
    XPLMGetDatavf_f,XPLMSetDatavf_f,XPLMGetDatab_f,XPLMSetDatab_f,void* reader,void* writer) {
    if(data.count(name))return nullptr;
    auto& d=data[name];d.name=name;d.type=type;d.read=read;d.write=writable?write:nullptr;
    d.reader=reader;d.writer=writer;return &d;
}
void XPLMUnregisterDataAccessor(XPLMDataRef ref) {
    const auto name=static_cast<Data*>(ref)->name;
    data.erase(name);
}
XPLMDataRef XPLMFindDataRef(const char* name) {
    if(!aircraft_provider_available&&std::string(name).rfind("AirbusFBW/",0)==0)return nullptr;
    if(!toliss_signatures_available&&std::string(name).rfind("toliss_airbus/",0)==0)return nullptr;
    auto it=data.find(name);if(it!=data.end())return &it->second;
    Data d;d.name=name;std::string n=name;
    if(n=="AirbusFBW/ParkBrake"&&!toliss_taxi_controls)return nullptr;
    if(n=="AirbusFBW/ParkBrake"||n=="AirbusFBW/TillerInputOverride"||n=="AirbusFBW/BrakePedalInputOverride"||
       n=="sim/cockpit2/controls/park_brake_valve")d.type=xplmType_Int;
    if(n=="sim/flightmodel/controls/parkbrake"||n=="AirbusFBW/TillerOvrdValue"||
       n=="AirbusFBW/BrakePedalInputLeft"||n=="AirbusFBW/BrakePedalInputRight"||
       n=="laminar/B738/parking_brake_pos"||n=="laminar/B738/nosewheel_steer_override"||
       n=="laminar/B738/toe_brake_override"||n=="laminar/B738/throttle_override")d.type=xplmType_Float;
    if(n=="AirbusFBW/throttle_input") {d.values.resize(5);d.type=xplmType_FloatArray;}
    if(n=="sim/joystick/joy_mapped_axis_value") {d.values.resize(81);d.type=xplmType_FloatArray;}
    if(n=="sim/joystick/joy_mapped_axis_avail") {d.values.resize(81);d.type=xplmType_IntArray;}
    if(n.find("on_ground")!=std::string::npos) {d.values.resize(3);d.type=xplmType_IntArray;}
    if(n=="sim/operation/override/override_wheel_steer"||n=="sim/operation/override/override_toe_brakes"||
       n=="sim/operation/override/override_throttles")d.type=xplmType_Int;
    if(n=="sim/aircraft/overflow/acf_gear_steers"||n=="sim/flightmodel2/engines/engine_is_burning_fuel") {
        d.values.resize(3);d.type=xplmType_IntArray;
    }
    if(n=="sim/flightmodel/engine/ENGN_thro_use"||n=="sim/flightmodel/engine/ENGN_thro"||n=="sim/flightmodel2/engines/N1_percent"||
       n=="sim/flightmodel2/engines/thrust_reverser_deploy_ratio"||
       n=="sim/aircraft/parts/acf_gear_znodef"||n.find("sim/flightmodel2/gear/tire_steer_")==0) {
        d.values.resize(3);d.type=xplmType_FloatArray;
    }
    if(n=="sim/cockpit2/controls/left_brake_ratio"||n=="sim/cockpit2/controls/right_brake_ratio")d.type=xplmType_Float;
    if(n.find("throttle_ratio")!=std::string::npos) {d.values.resize(2);d.type=xplmType_FloatArray;}
    if(n.find("speedbrake1")!=std::string::npos) {d.values.resize(8);d.type=xplmType_FloatArray;}
    if(n.find("DUBrightness")!=std::string::npos) {d.values.assign(8,1);d.type=xplmType_FloatArray;}
    if(n=="sim/cockpit2/switches/instrument_brightness_ratio") {d.values.assign(32,1);d.type=xplmType_FloatArray;}
    if(n=="aero787/cockpit/mfd/defaultNavDisplays") {d.values.assign(6,0);d.type=xplmType_IntArray;}
    if(n=="sim/cockpit2/switches/beacon_on"||n=="sim/cockpit/switches/EFIS_map_range_selector")d.type=xplmType_Int;
    if(n=="sim/cockpit2/switches/landing_lights_switch") {d.values.assign(16,0);d.type=xplmType_FloatArray;}
    if(n.find("bus_volts")!=std::string::npos) {d.values.assign(2,28);d.type=xplmType_FloatArray;}
    if(n.find("matrix")!=std::string::npos) {d.values.resize(16);d.type=xplmType_FloatArray;}
    if(n=="sim/cockpit2/tcas/targets/modeS_id") {d.values.assign(64,0);d.type=xplmType_IntArray;}
    if(n=="sim/cockpit2/tcas/targets/position/lat"||n=="sim/cockpit2/tcas/targets/position/lon"||
       n=="sim/cockpit2/tcas/targets/position/psi"||n=="sim/cockpit2/tcas/targets/position/V_msc"||
       n=="sim/cockpit2/tcas/targets/position/vx"||n=="sim/cockpit2/tcas/targets/position/vz") {
        d.values.assign(64,0);d.type=xplmType_FloatArray;
    }
    if(n=="sim/cockpit2/tcas/targets/flight_id"||n=="sim/cockpit2/tcas/targets/icao_type") {
        d.type=xplmType_Data;d.bytes.assign(512,'\0');
        d.bytes.replace(8,n.find("flight_id")!=std::string::npos?7:4,n.find("flight_id")!=std::string::npos?"AFR2545":"B77W");
    }
    if(n.find("MAPAvail")!=std::string::npos)d.values[0]=1;
    if(n.find("NDmode")!=std::string::npos)d.values[0]=2;
    if(n.find("acf_ICAO")!=std::string::npos||n=="sim/aircraft/view/acf_ui_name")d.type=xplmType_Data;
    if(fms_enabled&&n.rfind("AirbusFBW/MCDU2",0)==0)d.type=xplmType_Data;
    if(n=="AirbusFBW/ECAMFlightPhase")d.type=xplmType_Int;
    if(n=="laminar/A333/data/flight_phase")d.type=xplmType_Double;
    if(n=="sim/cockpit2/EFIS/map_range"||n=="sim/cockpit2/EFIS/map_range_copilot")d.type=xplmType_Int;
    if(n=="sim/cockpit2/EFIS/map_range_nm"||n=="sim/cockpit2/EFIS/map_range_nm_copilot")d.type=xplmType_Float;
    if(n=="sim/flightmodel/position/latitude")d.values[0]=30;
    if(n=="sim/flightmodel/position/longitude")d.values[0]=120.012;
    if(n=="sim/flightmodel/position/psi")d.values[0]=90;
    if(n=="sim/flightmodel/position/groundspeed")d.values[0]=50;
    return &data.emplace(n,std::move(d)).first->second;
}
int XPLMCountDataRefs() {return static_cast<int>(registered_datarefs().size());}
void XPLMGetDataRefsByIndex(int offset,int count,XPLMDataRef* out) {
    const auto refs=registered_datarefs();
    for(int i=0;i<count;++i)out[i]=offset+i<static_cast<int>(refs.size())?refs[offset+i]:nullptr;
}
void XPLMGetDataRefInfo(XPLMDataRef ref,XPLMDataRefInfo_t* out) {
    const auto& d=*static_cast<Data*>(ref);out->name=d.name.c_str();out->type=d.type;out->writable=1;out->owner=42;
}
void* XPLMFindSymbol(const char* name) {
    if(std::strcmp(name,"XPLMCountDataRefs")==0)return reinterpret_cast<void*>(&XPLMCountDataRefs);
    if(std::strcmp(name,"XPLMGetDataRefsByIndex")==0)return reinterpret_cast<void*>(&XPLMGetDataRefsByIndex);
    if(std::strcmp(name,"XPLMGetDataRefInfo")==0)return reinterpret_cast<void*>(&XPLMGetDataRefInfo);
    return nullptr;
}
int XPLMCanWriteDataRef(XPLMDataRef r) {
    const auto& name=static_cast<Data*>(r)->name;
    return name!="sim/cockpit2/EFIS/map_range_nm"&&name!="sim/cockpit2/EFIS/map_range_nm_copilot";
}
XPLMDataTypeID XPLMGetDataRefTypes(XPLMDataRef r) {return static_cast<Data*>(r)->type;}
int XPLMGetDatai(XPLMDataRef r) {return static_cast<int>(static_cast<Data*>(r)->values[0]);}
float XPLMGetDataf(XPLMDataRef r) {return static_cast<float>(static_cast<Data*>(r)->values[0]);}
double XPLMGetDatad(XPLMDataRef r) {return static_cast<Data*>(r)->values[0];}
void XPLMSetDatai(XPLMDataRef r,int v) {
    ++setter_count;
    auto& ref=*static_cast<Data*>(r);
    ref.values[0]=v;
    if(v<0||v>5)return;
    if(ref.name=="sim/cockpit2/EFIS/map_range")MockSet("sim/cockpit2/EFIS/map_range_nm",0,10*(1<<v));
    if(ref.name=="sim/cockpit2/EFIS/map_range_copilot")MockSet("sim/cockpit2/EFIS/map_range_nm_copilot",0,10*(1<<v));
}
void XPLMSetDataf(XPLMDataRef r,float v) {++setter_count;static_cast<Data*>(r)->values[0]=v;}
void XPLMSetDatad(XPLMDataRef r,double v) {++setter_count;static_cast<Data*>(r)->values[0]=v;}
int XPLMGetDatavi(XPLMDataRef r,int* out,int off,int count) {auto& v=static_cast<Data*>(r)->values;if(!out)return static_cast<int>(v.size());int n=std::max(0,std::min(count,static_cast<int>(v.size())-off));for(int i=0;i<n;++i)out[i]=static_cast<int>(v[i+off]);return n;}
int XPLMGetDatavf(XPLMDataRef r,float* out,int off,int count) {auto& v=static_cast<Data*>(r)->values;if(!out)return static_cast<int>(v.size());int n=std::max(0,std::min(count,static_cast<int>(v.size())-off));for(int i=0;i<n;++i)out[i]=static_cast<float>(v[i+off]);return n;}
void XPLMSetDatavi(XPLMDataRef r,int* in,int off,int count) {++setter_count;auto& v=static_cast<Data*>(r)->values;for(int i=0;i<count;++i)v.at(i+off)=in[i];}
void XPLMSetDatavf(XPLMDataRef r,float* in,int off,int count) {++setter_count;auto& v=static_cast<Data*>(r)->values;for(int i=0;i<count;++i)v.at(i+off)=in[i];}
int XPLMGetDatab(XPLMDataRef r,void* out,int off,int count) {auto& d=*static_cast<Data*>(r);const auto str=d.name=="sim/aircraft/view/acf_ICAO"?aircraft_icao:d.name=="sim/aircraft/view/acf_ui_name"?aircraft_ui_name:d.bytes;
    if(!out)return static_cast<int>(str.size()+1);int n=std::max(0,std::min(count,static_cast<int>(str.size()+1)-off));std::memcpy(out,str.c_str()+off,n);return n;}
int XPLMRegisterDrawCallback(XPLMDrawCallback_f cb,XPLMDrawingPhase,int,void*) {draw=cb;return 1;}
int XPLMUnregisterDrawCallback(XPLMDrawCallback_f,XPLMDrawingPhase,int,void*) {draw=nullptr;return 1;}
XPLMWindowID XPLMCreateWindowEx(XPLMCreateWindow_t* p) {auto* w=new Win{*p};windows.push_back(w);return w;}
void XPLMDestroyWindow(XPLMWindowID id) {auto* w=static_cast<Win*>(id);if(focused==w)focused=nullptr;windows.erase(std::remove(windows.begin(),windows.end(),w),windows.end());delete w;}
void XPLMGetScreenBoundsGlobal(int* l,int* t,int* r,int* b) {if(l)*l=0;if(t)*t=1080;if(r)*r=1920;if(b)*b=0;}
void XPLMGetWindowGeometry(XPLMWindowID id,int* l,int* t,int* r,int* b) {const auto& w=static_cast<Win*>(id)->params;*l=w.left;*t=w.top;*r=w.right;*b=w.bottom;}
void XPLMSetWindowGeometry(XPLMWindowID id,int l,int t,int r,int b) {auto& w=static_cast<Win*>(id)->params;w.left=l;w.top=t;w.right=r;w.bottom=b;}
int XPLMGetWindowIsVisible(XPLMWindowID id) {return static_cast<Win*>(id)->params.visible;}
void XPLMSetWindowIsVisible(XPLMWindowID id,int v) {static_cast<Win*>(id)->params.visible=v;}
void XPLMSetWindowResizingLimits(XPLMWindowID,int,int,int,int) {}
void XPLMSetWindowTitle(XPLMWindowID id,const char* title) {static_cast<Win*>(id)->title=title;}
void XPLMTakeKeyboardFocus(XPLMWindowID id) {auto* next=static_cast<Win*>(id);if(focused&&focused!=next)focused->params.handleKeyFunc(focused,0,0,0,nullptr,1);focused=next;}
int XPLMHasKeyboardFocus(XPLMWindowID id) {return id==focused;}
void XPLMBringWindowToFront(XPLMWindowID) {}
#ifdef OANS_PREVIEW_GL
void XPLMSetGraphicsState(int fog,int texture,int lighting,int alpha,int blend,int depth,int write) {
    auto set=[](GLenum cap,bool on){if(on)glEnable(cap);else glDisable(cap);};
    set(GL_FOG,fog);set(GL_TEXTURE_2D,texture>0);set(GL_LIGHTING,lighting);set(GL_ALPHA_TEST,alpha);
    set(GL_BLEND,blend);set(GL_DEPTH_TEST,depth);glDepthMask(write?GL_TRUE:GL_FALSE);
}
void XPLMGenerateTextureNumbers(int* out,int count) {glGenTextures(count,reinterpret_cast<GLuint*>(out));}
void XPLMBindTexture2d(int texture,int) {glBindTexture(GL_TEXTURE_2D,texture);}
#else
void XPLMSetGraphicsState(int,int,int,int,int,int,int) {}
void XPLMGenerateTextureNumbers(int* out,int count) {for(int i=0;i<count;++i)out[i]=i+1;}
void XPLMBindTexture2d(int,int) {}
#endif
void XPLMDrawString(float*,int,int,const char* text,int*,XPLMFontID font) {
    if(window_text&&(font==xplmFont_Proportional||std::all_of(text,text+std::strlen(text),[](unsigned char c){return c<128;}))) {
        *window_text+=text;*window_text+='\n';
    }
}
float XPLMMeasureString(XPLMFontID,const char*,int count) {return count*6.0f;}
XPLMPluginID XPLMGetMyID() {return 42;}
void XPLMGetVersions(int* xp,int* sdk,XPLMHostApplicationID* host) {*xp=120000;*sdk=400;*host=xplm_Host_XPlane;}
void XPLMGetPluginInfo(XPLMPluginID,char*,char* path,char*,char*) {if(path)std::strcpy(path,plugin_path.c_str());}
void XPLMEnableFeature(const char*,int) {}
static XPLMLanguageCode mock_language=xplm_Language_English;
__declspec(dllexport) void MockSetLanguage(int language) {mock_language=static_cast<XPLMLanguageCode>(language);}
XPLMLanguageCode XPLMGetLanguage() {return mock_language;}
void XPLMSetMenuItemName(XPLMMenuID menu,int index,const char* label,int) {
    for(size_t i=0;i<menu_items.size();++i)if(item_menus[i]==menu&&item_local_indices[i]==index)menu_items[i].first=label;
}
XPLMMenuID XPLMFindPluginsMenu() {return reinterpret_cast<void*>(1);}
XPLMMenuID XPLMCreateMenu(const char*,XPLMMenuID,int,XPLMMenuHandler_f handler,void*) {menu_handler=handler;return reinterpret_cast<void*>(next_menu++);}
void XPLMDestroyMenu(XPLMMenuID menu) {menu_sizes.erase(menu);
    if(menu_sizes.empty()) {menu_handler=nullptr;menu_items.clear();item_menus.clear();item_local_indices.clear();item_checks.clear();item_enabled.clear();next_menu=2;}}
int XPLMAppendMenuItem(XPLMMenuID menu,const char* label,void* item,int) {if(menu==reinterpret_cast<void*>(1))return 0;
    const int index=menu_sizes[menu]++;
    menu_items.emplace_back(label,item);item_menus.push_back(menu);item_local_indices.push_back(index);item_checks.push_back(xplm_Menu_NoCheck);item_enabled.push_back(true);return index;}
void XPLMAppendMenuSeparator(XPLMMenuID menu) {
    const int index=XPLMAppendMenuItem(menu,"",nullptr,0);
    XPLMEnableMenuItem(menu,index,0);
}
void XPLMEnableMenuItem(XPLMMenuID menu,int index,int enabled) {
    for(size_t i=0;i<menu_items.size();++i)if(item_menus[i]==menu&&item_local_indices[i]==index)item_enabled[i]=enabled!=0;
}
void XPLMRemoveMenuItem(XPLMMenuID,int) {}
void XPLMCheckMenuItem(XPLMMenuID menu,int index,XPLMMenuCheck check) {
    for(size_t i=0;i<menu_items.size();++i)if(item_menus[i]==menu&&item_local_indices[i]==index)item_checks[i]=check;
}
void XPLMGetNthAircraftModel(int,char* name,char* path) {std::strcpy(name,"a320.acf");std::strcpy(path,model_path.c_str());}
float XPLMGetElapsedTime() {return elapsed;}
int XPLMGetCycleNumber() {return static_cast<int>(elapsed*60);}
void XPLMRegisterFlightLoopCallback(XPLMFlightLoop_f cb,float,void*) {loop=cb;}
void XPLMUnregisterFlightLoopCallback(XPLMFlightLoop_f,void*) {loop=nullptr;}
void XPLMGetSystemPath(char* path) {std::strcpy(path,system_path.c_str());}
void XPLMDebugString(const char*) {}
XPLMCommandRef XPLMFindCommand(const char* name) {auto& c=commands[name];c.name=name;return &c;}
XPLMCommandRef XPLMCreateCommand(const char* name,const char*) {return XPLMFindCommand(name);}
void XPLMCommandOnce(XPLMCommandRef id) {
    auto& c=*static_cast<Command*>(id);
    if(c.handler)c.handler(id,xplm_CommandBegin,c.data);
    fms_command(c.name);
    const std::string prefix="laminar/B738/EFIS_control/";
    if(c.name.rfind(prefix,0)==0) {
        const auto suffix=c.name.substr(prefix.size());
        const auto split=suffix.find('/');
        if(split!=std::string::npos) {
            const auto action=suffix.substr(split+1);
            if(action=="map_range_up"||action=="map_range_dn") {
                const auto selector="laminar/B738/EFIS/"+suffix.substr(0,split)+"/map_range";
                const auto old=MockGet(selector.c_str(),0);
                MockSet(selector.c_str(),0,std::clamp(old+(action=="map_range_up"?1:-1),0.,7.));
            }
        }
    }
    if(c.handler)c.handler(id,xplm_CommandEnd,c.data);
}
void XPLMRegisterCommandHandler(XPLMCommandRef id,XPLMCommandCallback_f cb,int,void* ptr) {auto& c=*static_cast<Command*>(id);c.handler=cb;c.data=ptr;++command_handlers;}
void XPLMUnregisterCommandHandler(XPLMCommandRef id,XPLMCommandCallback_f,int,void*) {static_cast<Command*>(id)->handler=nullptr;--command_handlers;}
}
