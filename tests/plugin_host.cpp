// Loads the real plugin into a private mock SDK process; never attaches to X-Plane.
#include <windows.h>
#include <array>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <vector>
#include "test_support.hpp"
#include "menu_layout.hpp"
#include "aircraft/magknight/identity.hpp"
#include "aircraft/efis_zoom.hpp"
template<class T>T function(HMODULE module,const char* name){auto p=GetProcAddress(module,name);verify(p!=nullptr,std::string("missing export ")+name);return reinterpret_cast<T>(p);}
int main(int argc,char** argv){
 SetErrorMode(SEM_FAILCRITICALERRORS|SEM_NOGPFAULTERRORBOX|SEM_NOOPENFILEERRORBOX);
 if(argc!=5&&argc!=6)return 2;
 const std::string mode=argc==6?argv[5]:"";
 const bool magknight=mode.rfind("magknight",0)==0;
 HMODULE mock=nullptr,plugin=nullptr;void(*stop)()=nullptr;
 try{
  mock=LoadLibraryExW(std::filesystem::u8path(argv[1]).c_str(),nullptr,LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR|LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);verify(mock!=nullptr,"load mock SDK");
  auto configure=function<void(*)(const char*,const char*,const char*)>(mock,"MockConfigure");configure(argv[2],argv[3],argv[4]);
  const bool toliss_taxi=mode=="auto-taxi-toliss";
  if(toliss_taxi||mode=="btv")function<void(*)()>(mock,"MockTolissTaxiControls")();
  function<void(*)()>(mock,"MockInitFms")();
  auto set=function<void(*)(const char*,int,double)>(mock,"MockSet");
  auto advance=function<void(*)(float)>(mock,"MockAdvance");
  auto get=function<double(*)(const char*,int)>(mock,"MockGet");
  auto cmd=function<void(*)(const char*)>(mock,"MockCommand");
  auto focus=function<int(*)()>(mock,"MockFocus");auto key=function<void(*)(int)>(mock,"MockKey");
  const auto visible_window=function<int(*)(const char*)>(mock,"MockVisibleWindow");
  const auto geometry=function<void(*)(int,int*,int*,int*,int*)>(mock,"MockWindowRect");
  const auto pointer=function<int(*)(int,int,int,int,int)>(mock,"MockPointer");
  const auto click_at=[&](int window,int x,int y,int right=0) {
   int l,t,r,b;geometry(window,&l,&t,&r,&b);
   pointer(window,1,l+x,b+y,right);
   pointer(window,3,l+x,b+y,right);
  };
  auto resources=function<int(*)()>(mock,"MockResources");auto writes=function<int(*)()>(mock,"MockSetters");
  auto observers=function<int(*)(const char*)>(mock,"MockCommandObservers");
  auto menu_click=function<void(*)(int)>(mock,"MockMenuClick");auto menu_checked=function<int(*)(int)>(mock,"MockMenuChecked");
  const auto dispatch_menu_item=function<void(*)(int)>(mock,"MockDispatchMenuItem");
  const auto menu_count=function<int(*)()>(mock,"MockMenuItems");
  const auto zoom_entry=[](const auto& e){return std::string(e.parent)=="zoom_mode"&&e.action!=42&&e.action!=44;};
  const auto native_zoom_menu=[&]{
   int count=0;
   for(const auto& e:oans::menu_layout)if(!zoom_entry(e))++count;
   return menu_count()==count;
  };
  auto menu=[&](const char* id){
   int index=0;
   const bool hidden=native_zoom_menu();
   for(const auto& e:oans::menu_layout) {
    if(hidden&&zoom_entry(e))continue;
    if(std::string(e.id)==id)return index;
    ++index;
   }
   throw std::runtime_error(std::string("missing menu ID: ")+id);
  };
  const auto package=std::filesystem::u8path(argv[2]).parent_path().parent_path();
  auto read=[](const auto& path){std::ifstream f(path);std::ostringstream out;out<<f.rdbuf();return out.str();};
  auto report=[&](){cmd("toliss_oans/diagnostics");return read(package/"interfaces.txt");};
  auto wait=[&](int frames){for(int i=0;i<frames;++i){advance(.1f);Sleep(2);}};
  plugin=LoadLibraryExW(std::filesystem::u8path(argv[2]).c_str(),nullptr,LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR|LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);verify(plugin!=nullptr,"load actual plugin");
  stop=function<void(*)()>(plugin,"XPluginStop");auto disable=function<void(*)()>(plugin,"XPluginDisable");auto enable=function<int(*)()>(plugin,"XPluginEnable");
  function<void(*)(void(*)())>(mock,"MockSetDisableCallback")(disable);
  auto message=function<void(*)(int,int,void*)>(plugin,"XPluginReceiveMessage");
  char name[256],sig[256],desc[256];
  auto start=function<int(*)(char*,char*,char*)>(plugin,"XPluginStart");
  auto set_icao=function<void(*)(const char*)>(mock,"MockAircraftIcao");
  const auto mk_id=magknight?oans::magknight::identify(std::filesystem::u8path(argv[4])):std::string{};
  if(magknight) {
   verify(!mk_id.empty(),"valid Magknight fixture identity");
   set_icao(mode=="magknight-corrected-icao"?"B78X":mk_id=="B78X"?"B789":mk_id.c_str());
   set("aero787/cockpit/mfd/defaultNavDisplays",0,1);set("aero787/cockpit/mfd/defaultNavDisplays",4,1);
   set("aero787/cockpit/lights/inbdDisplayR",0,5);
   set("aero787/nav/irs/aligned",0,1);set("aero787/cockpit/lights/inbdDisplayL",0,5);
   set("sim/cockpit2/EFIS/map_range_nm",0,5);set("sim/cockpit2/EFIS/map_mode",0,2);
  }
  const bool a350_start=mode=="a359"||mode=="a35k";
  if(a350_start) {
   set_icao(mode=="a359"?"A359":"A35K");
  }
  if(mode!="a350-switch"&&!magknight)
   scenario((mode.empty()||mode=="language")?"native/cold-start-position-confirmation":"native/cache/"+mode);
  verify(start(name,sig,desc)==1&&enable()==1,"start and enable");
  if(mode=="zoom"||mode=="zoom-zibo") {
   scenario("native/nd-zoom");
   const bool zibo=mode=="zoom-zibo";
   if(zibo) {
    const auto model=std::filesystem::u8path(argv[3])/"zoom-zibo.acf";
    {std::ofstream f(model);f<<"P acf/_studio Laminar Research modified by Zibo and Twkster\nP acf/_ICAO B738\nP acf/_cgZ 59.5\nP _gear/0/_gear_z 13.59\n";}
    configure(argv[2],argv[3],model.u8string().c_str());
    set_icao("B738");message(0,106,nullptr);message(0,102,nullptr);
    set("laminar/B738/EFIS_control/capt/map_mode_pos",0,2);
    set("laminar/B738/EFIS_control/fo/map_mode_pos",0,2);
   }
   const auto label=function<const char*(*)(int)>(mock,"MockMenuLabel");
   const auto project=function<void(*)()>(mock,"MockProject");
   const auto wheel=function<int(*)(int,int,int,int)>(mock,"MockWheel");
   const auto* selector=zibo?"laminar/B738/EFIS/capt/map_range":"AirbusFBW/NDrangeCapt";
   const auto* fo_selector=zibo?"laminar/B738/EFIS/fo/map_range":"AirbusFBW/NDrangeFO";
   set("sim/graphics/view/view_type",0,1026);
   set("sim/graphics/view/window_width",0,1920);
   set("sim/graphics/view/window_height",0,1080);
   for(int index:{0,5,10,15})set("sim/graphics/view/acf_matrix",index,1);
   set("sim/graphics/view/acf_matrix",13,zibo?-.57:-1.47);
   set("sim/graphics/view/acf_matrix",14,zibo?17.3:15.8);
   set("sim/graphics/view/projection_matrix_3d",0,.7);
   set("sim/graphics/view/projection_matrix_3d",5,.7);
   set("sim/graphics/view/projection_matrix_3d",11,1);
   wait(60);
   const auto screen_point=[&](double u,double v) {
    project();
    const auto state=report();
    const auto start=state.find(" side=0 valid=1 xy=",state.find("click_projection time="));
    verify(start!=std::string::npos,"captain ND projection available");
    std::array<double,4> xs{},ys{};
    char comma;
    std::istringstream corners(state.substr(start+std::string(" side=0 valid=1 ").size()));
    std::string marker;
    for(int i=0;i<4;++i) {
     corners>>marker;
     // The coordinate token starts with xy= before the first number.
     std::istringstream point(marker.substr(3));
     verify(bool(point>>xs[i]>>comma>>ys[i])&&comma==',',"read projected ND corner");
    }
    const auto pixel=[&](const auto& a){return int(std::lround((1-v)*((1-u)*a[0]+u*a[1])+v*((1-u)*a[3]+u*a[2])));};
    return std::pair{pixel(xs),pixel(ys)};
   };
   const auto scroll=[&](int clicks) {
    const auto [x,y]=screen_point(.5,.5);
    return wheel(1,x,y,clicks);
   };
   const auto open=[&]{return report().find("ND_state side=0 enabled=1")!=std::string::npos;};
   const auto [native_x,native_y]=screen_point(.5,.5);
   const auto model_dir=std::filesystem::u8path(argv[4]).parent_path();
   const auto zoom_profile=oans::efis_zoom::inspect(model_dir,zibo?"zibo":"toliss","A320");
   const bool patched=zoom_profile.installed();
   verify(native_zoom_menu()==patched,"compact zoom settings for knob-equipped A320");
   if(patched) {
    for(int side:{0,1})
     verify(report().find("OANS_switch side="+std::to_string(side)+" visible=0")!=std::string::npos,"patched A320 hides both ND switches");
    const auto saved=read(package/"config.ini");
    {std::ofstream f(package/"config.ini",std::ios::app);f<<"\nzoom_input=wheel\nzoom_mode=wheel_all\n";}
    cmd("toliss_oans/reload");
    {std::ofstream f(package/"config.ini");f<<saved;}
    verify(!scroll(1)&&!open(),"ND cannot enter OANS by wheel on patched A320");
    set(selector,0,1);
    set(fo_selector,0,3);
    verify(!wheel(1,native_x,native_y,1)&&get(selector,0)==1,"ND cannot change native range");
   } else {
    verify(menu_checked(menu("zoom_wheel"))&&menu_checked(menu("zoom_keep_switch")),"default wheel input keeps OANS button");
    verify(std::string(label(menu("zoom_separator"))).empty(),"native separator occupies its own menu row");
    verify(!scroll(1)&&!open(),"wheel does not open OANS when button is retained");
    const auto switch_state=report();
    const auto box=switch_state.find(" bounds=",switch_state.find("OANS_switch side=0 visible=1"));
    verify(box!=std::string::npos,"OANS switch shown at native minimum");
    double l,b,r,t;
    char comma;
    std::istringstream bounds(switch_state.substr(box+8));
    verify(bool(bounds>>l>>comma>>b>>comma>>r>>comma>>t),"read OANS switch bounds");
    const auto [x,y]=screen_point((l+r)/1200,1-(b+t)/1200);
    pointer(1,1,x,y,0);
    pointer(1,3,x,y,0);
    verify(open(),"OANS button opens airport map");
    cmd("toliss_oans/capt_nd");
    menu_click(menu("zoom_wheel_only"));
    menu_click(menu("zoom_buttons"));
    menu_click(menu("zoom_wheel_all"));
    dispatch_menu_item(menu("zoom_wheel_all"));
    verify(menu_checked(menu("zoom_buttons"))&&menu_checked(menu("zoom_wheel_only"))&&!menu_checked(menu("zoom_wheel_all")),
           "button input disables wheel choices and retains the last wheel setting");
    cmd("toliss_oans/reload");
    menu_click(menu("zoom_wheel"));
    verify(menu_checked(menu("zoom_wheel"))&&menu_checked(menu("zoom_wheel_only")),"return to saved wheel choice after reload");
    set(selector,0,1);
    project();
    verify(!wheel(1,native_x,native_y,1)&&get(selector,0)==1&&!open(),"OANS-only mode leaves native range alone");
    set(selector,0,0);
    verify(scroll(1)&&open(),"OANS-only mode opens on inward tick at native minimum");
    verify(scroll(-1)&&!open()&&get(selector,0)==0,"outward tick returns to native minimum");
    menu_click(menu("zoom_wheel_all"));
    set(selector,0,2);
    set(fo_selector,0,3);
    verify(scroll(1)&&get(selector,0)==1&&get(fo_selector,0)==3&&!open(),"all ranges controls only the ND under the cursor");
    verify(scroll(1)&&get(selector,0)==0&&!open(),"reaching native minimum leaves OANS closed");
    verify(scroll(1)&&open(),"one further inward tick enters OANS");
    verify(scroll(1)&&report().find("view=0 panel=0 range_nm=1 ")!=std::string::npos,"wheel zooms inside OANS");
    verify(scroll(-1)&&scroll(-1)&&!open()&&get(selector,0)==0,"wheel exits OANS to native minimum");
    verify(scroll(-1)&&get(selector,0)==1,"wheel continues out through native ranges");
   }
   verify(get("calibra/efis/ready",0)==(patched?1:0),"EFIS readiness follows installed ZOOM controls");
   if(!zibo) {
    const char* capt="calibra/efis/range_capt";
    const char* fo="calibra/efis/range_fo";
    // Projected A320 knob centres under the fixed mock camera.
    project();
    if(zoom_profile.projected_wheel()) {
     verify(!wheel(1,900,617,-1)&&get(capt,0)==1,"outside EFIS passes through");
     verify(wheel(1,872,617,-1)&&get(capt,0)==0&&!open(),"knob 20 to 10");
     verify(wheel(1,872,617,-1)&&get(capt,0)==-1&&open(),"knob 10 to ZOOM");
     verify(report().find("OANS_switch side=0 visible=0 checked=1")!=std::string::npos,"ZOOM keeps ND switch hidden");
     verify(wheel(1,872,617,1)&&get(capt,0)==0&&!open(),"knob ZOOM to 10");
     verify(wheel(1,872,617,-1)&&wheel(1,872,617,-1)&&get(capt,0)==-2,"knob selects 1 NM");
     verify(menu_checked(menu("zoom_buttons")),"default knob only");
     menu_click(menu("zoom_wheel"));
     verify(menu_checked(menu("zoom_wheel"))&&scroll(1)&&get(capt,0)==-3,"optional wheel zoom");
     verify(scroll(-1)&&get(capt,0)==-2,"wheel zoom out");
     menu_click(menu("zoom_buttons"));
     verify(scroll(1)&&get(capt,0)==-2,"ND wheel cannot zoom in");
     verify(scroll(-3)&&get(capt,0)==-2&&open(),"ND wheel cannot zoom out or leave OANS");
     for(int next:{-1,0,1})verify(wheel(1,872,617,1)&&get(capt,0)==next,"knob resumes ND scale without skipping 10");
     verify(wheel(1,1048,617,-1)&&get(fo,0)==2&&get(capt,0)==1,"FO wheel independent");
     verify(wheel(1,1048,617,1)&&get(fo,0)==3,"FO wheel reverses");
    } else verify(!wheel(1,872,617,-1),"stock cockpit keeps native wheel");
    if(!patched) {
     set(capt,0,-1);
     verify(!open()&&get(capt,0)==0,"stock cockpit ignores ZOOM writes");
    } else {
     int step=0;
     for(double nm:{2.5,1.,.5,.25,.1}) {
      set(capt,0,--step);
      std::ostringstream expected;expected<<"view=0 panel=0 range_nm="<<nm<<" ";
      verify(get(capt,0)==step&&get(selector,0)==0&&get(fo,0)==3&&open()&&
             report().find(expected.str())!=std::string::npos,"EFIS captain zoom detent");
     }
     set(fo,0,-2);
     verify(get(capt,0)==-5&&get(fo,0)==-2&&get(fo_selector,0)==0,"independent FO zoom");
     for(int i=0;i<=5;++i) {
      set(capt,0,i);
      verify(!open()&&get(selector,0)==i&&get(capt,0)==i&&get(fo,0)==-2,"native EFIS detent");
     }
     set(fo,0,0);
    }
   }
   stop();stop=nullptr;
   verify(resources()==0,"ND zoom test releases resources");
   FreeLibrary(plugin);FreeLibrary(mock);return 0;
  }
  const auto open_planner_without_nd=[&] {
   const auto state=report();
   verify(state.find("AIRCRAFT_IDENTIFICATION state=UNSUPPORTED plugin_enabled=1")!=std::string::npos,
          "unsupported aircraft keeps the plugin enabled without an ND backend");
   menu_click(menu("route_plan"));const int route=visible_window("ToLiss OANS - Route Plan");
   verify(route>=0,"route planner opens from the menu");
   const auto window_text=function<const char*(*)(int)>(mock,"MockWindowText");
   const std::string shown=window_text(route);
   verify(shown.find("Auto taxi\n")!=std::string::npos&&shown.find("Show on ND\n")!=std::string::npos&&
          shown.find("Plan\n")!=std::string::npos&&shown.find("Stop show\n")==std::string::npos,
          "route planner keeps planning, taxi and the disabled ND action visible");
   return route;
  };
  if(a350_start) {
   wait(60);
   const int route=open_planner_without_nd();
   const auto window_text=function<const char*(*)(int)>(mock,"MockWindowText");
   set("sim/flightmodel2/gear/on_ground",0,1);set("sim/flightmodel2/gear/on_ground",1,1);
   set("sim/aircraft/overflow/acf_gear_steers",0,1);set("sim/aircraft/parts/acf_gear_znodef",0,-7);
   set("sim/aircraft/parts/acf_gear_znodef",1,8);set("sim/aircraft/gear/acf_nw_steerdeg1",0,60);
   set("sim/aircraft/engine/acf_num_engines",0,2);
   for(int i:{0,1}) {
    set("sim/flightmodel2/engines/engine_is_burning_fuel",i,1);
    set("sim/flightmodel2/engines/N1_percent",i,20);
   }
   set("sim/time/sim_speed",0,1);set("sim/flightmodel/position/groundspeed",0,0);
   set("sim/flightmodel/position/latitude",0,30.0007);set("sim/flightmodel/position/longitude",0,120.02015);
   set("sim/flightmodel/position/psi",0,190);
   click_at(route,35,160);
   for(char c:std::string("[ZALT] PPOS-A1-RW09"))key(c);
   const char* steering_override="sim/operation/override/override_wheel_steer";
   set(steering_override,0,0);
   key(13);wait(10);
   verify(get(steering_override,0)==0&&report().find("airport=NONE requested=\n")!=std::string::npos,
          "Enter cannot start taxi or load a route for ND display");
   click_at(route,35,100);wait(10);
   verify(get(steering_override,0)==0&&report().find("airport=NONE requested=\n")!=std::string::npos,
          "disabled ND button cannot start taxi or load a route for ND display");
   click_at(route,245,100);
   verify(std::string(window_text(route)).find("Put ... between route items")!=std::string::npos,
          "Plan still handles the route and shows feedback without an ND backend");
   click_at(route,35,160);
   function<void(*)(int,int,int)>(mock,"MockKeyFlags")('a',4,0x41);
   for(char c:std::string("PPOS-A1-RW09"))key(c);
   click_at(route,450,100);
   verify(get(steering_override,0)==1&&std::string(window_text(route)).find("Stop taxi")!=std::string::npos,
          std::string("Auto taxi button acquires generic controls: ")+window_text(route));
   advance(.025f);
   verify(get(steering_override,0)==1,"active taxi continues without an ND backend");
   disable();verify(get(steering_override,0)==0,"disabling releases the generic controls");
   stop();stop=nullptr;verify(resources()==0,"A350 stop releases resources");
   FreeLibrary(plugin);FreeLibrary(mock);return 0;
  }
  if(magknight) {
   wait(60);
   const auto menu_enabled=function<int(*)(int)>(mock,"MockMenuEnabled");
   verify(native_zoom_menu(),"787 has compact zoom settings");
   set("sim/flightmodel2/gear/on_ground",0,1);
   set("sim/flightmodel/position/latitude",0,30);set("sim/flightmodel/position/longitude",0,120.012);
   cmd("toliss_oans/nearest");wait(100);
   verify(report().find("airport=ZTEST")!=std::string::npos,"787 initial nearest airport");
   set("sim/flightmodel2/gear/on_ground",0,0);wait(2);
   set("sim/flightmodel/position/latitude",0,31.01);set("sim/flightmodel/position/longitude",0,120);
   wait(320);
   verify(report().find("airport=ZTEST")!=std::string::npos,"787 retains airport in flight beyond periodic interval");
   set("sim/flightmodel2/gear/on_ground",0,1);wait(100);
   verify(report().find("airport=ZALT")!=std::string::npos,"787 touchdown selects nearest airport");
   set("sim/flightmodel2/gear/on_ground",0,0);wait(2);
   set("sim/flightmodel/position/latitude",0,30.21);wait(2);
   verify(report().find("airport=ZALT")!=std::string::npos,"787 retains landing airport during go-around");
   set("sim/flightmodel2/gear/on_ground",0,1);wait(100);
   verify(report().find("airport=ZNEAR")!=std::string::npos,"787 second touchdown selects alternate airport");
   set("sim/cockpit/switches/EFIS_map_range_selector",0,3);wait(2);
   if(report().find("ND_state side=0 enabled=1")!=std::string::npos) {
    while(report().find("ND_state side=0 enabled=1")!=std::string::npos)cmd("toliss_oans/capt_nd");
   }
   set("sim/cockpit2/EFIS/map_range_nm",0,10);
   cmd("toliss_oans/capt_nd");
   verify(report().find("ND_state side=0 enabled=0")!=std::string::npos,"above 5 NM command cannot open OANS");
   set("sim/cockpit2/EFIS/map_range_nm",0,5);
   verify(report().find("AIRCRAFT_BACKEND id=magknight")!=std::string::npos,"Magknight adapter detected");
   verify(report().find("MAGKNIGHT_"+mk_id+" experimental=1 captain_only=0 fms=unavailable")!=std::string::npos,"canonical model profile selected independently of active ICAO");
   auto profile_name=mk_id;for(auto& c:profile_name)c=static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
   verify(read(package/"diagnostics.log").find(profile_name+".json")!=std::string::npos,"model-specific profile loaded");
   for(int expected:{0,1,2,0,1,2,0}) {
    const auto state=report();
    verify(state.find("OANS_switch side=0 visible=0 checked="+std::to_string(expected==2)+" display_mode="+std::to_string(expected))!=std::string::npos,"B788 actual command cycles off / half / full");
    verify(state.find("ND_state side=1 enabled=0 blocked=")!=std::string::npos,"787 FO interface available");
    cmd("toliss_oans/capt_nd");
   }
   for(int expected:{0,1,2,0}) {
    const auto state=report();
    verify(state.find("OANS_switch side=1 visible=0 checked="+std::to_string(expected==2)+" display_mode="+std::to_string(expected))!=std::string::npos,"787 FO cycles off / half / full");
    cmd("toliss_oans/fo_nd");
   }
   cmd("toliss_oans/fo_nd");cmd("toliss_oans/fo_nd");
   set("aero787/cockpit/lights/inbdDisplayR",0,0);
   verify(report().find("ND_state side=1 enabled=0 blocked=MAGKNIGHT 787 DISPLAY OFF OR IRS UNALIGNED")!=std::string::npos,"FO brightness gates FO only");
   set("aero787/cockpit/lights/inbdDisplayR",0,5);
   // Exercise the real flight-loop controller, including selector writes.
   set("sim/cockpit/switches/EFIS_map_range_selector",0,1);
   set("sim/flightmodel2/gear/on_ground",0,1);wait(2);
   verify(report().find("view=0 panel=0 range_nm=5")!=std::string::npos,"ground auto opens at 5 NM");
   for(double expected:{2.,1.,.5}) {
    set("sim/cockpit/switches/EFIS_map_range_selector",0,0);wait(2);
    verify(get("sim/cockpit/switches/EFIS_map_range_selector",0)==1,"inward turn recenters selector");
    std::ostringstream wanted;wanted<<"view=0 panel=0 range_nm="<<expected;
    verify(report().find(wanted.str())!=std::string::npos,"inward turn advances OANS range");
   }
   for(double expected:{1.,2.,5.}) {
    set("sim/cockpit/switches/EFIS_map_range_selector",0,2);wait(2);
    verify(get("sim/cockpit/switches/EFIS_map_range_selector",0)==1,"outward turn recenters selector");
    std::ostringstream wanted;wanted<<"view=0 panel=0 range_nm="<<expected;
    verify(report().find(wanted.str())!=std::string::npos,"outward turn advances OANS range");
   }
   set("sim/cockpit/switches/EFIS_map_range_selector",0,2);wait(2);
   verify(get("sim/cockpit/switches/EFIS_map_range_selector",0)==2&&report().find("ND_state side=0 enabled=0")!=std::string::npos,"outward turn at 5 exits to aircraft 10");
   set("sim/flightmodel2/gear/on_ground",0,0);wait(2);
   cmd("toliss_oans/capt_nd");
   verify(report().find("ND_state side=0 enabled=0")!=std::string::npos,"airborne command cannot open OANS");
   set("sim/flightmodel2/gear/on_ground",0,1);
   cmd("toliss_oans/capt_nd");
   for(double range:{.5,1.,2.5,5.}) {
    set("sim/cockpit2/EFIS/map_range_nm",0,range);
    verify(report().find("ND_state side=0 enabled=1 blocked=\n")!=std::string::npos,"B788 range up to 5 NM enables overlay");
   }
   for(double range:{0.,-1.,5.0001,10.,20.}) {
    set("sim/cockpit2/EFIS/map_range_nm",0,range);
    verify(report().find("ND_state side=0 enabled=1 blocked=SET PHYSICAL ND RANGE TO 5 NM OR LESS")!=std::string::npos,"B788 larger or invalid range hides overlay");
   }
   set("sim/cockpit2/EFIS/map_range_nm",0,5);
   set("aero787/cockpit/mfd/defaultNavDisplays",0,0);set("aero787/cockpit/mfd/defaultNavDisplays",1,1);
   verify(report().find("ND_state side=0 enabled=1 blocked=\n")!=std::string::npos,"right ND pane remains available");
   set("aero787/cockpit/mfd/defaultNavDisplays",1,0);
   verify(report().find("blocked=MAGKNIGHT 787 NAV DISPLAY NOT ACTIVE")!=std::string::npos,"no active ND pane hides overlay");
   set("aero787/cockpit/mfd/defaultNavDisplays",0,1);
   set("aero787/nav/irs/aligned",0,0);
   verify(report().find("blocked=MAGKNIGHT 787 DISPLAY OFF OR IRS UNALIGNED")!=std::string::npos,"IRS gates every variant");
   set("aero787/nav/irs/aligned",0,1);set("aero787/cockpit/lights/inbdDisplayL",0,0);
   verify(report().find("blocked=MAGKNIGHT 787 DISPLAY OFF OR IRS UNALIGNED")!=std::string::npos,"display brightness gates every variant");
   set("aero787/cockpit/lights/inbdDisplayL",0,5);set("sim/cockpit2/EFIS/map_mode",0,0);
   verify(report().find("blocked=SELECT MAP / PLAN")!=std::string::npos,"unsupported map mode hides overlay");
   set("sim/cockpit2/EFIS/map_mode",0,4);
   verify(report().find("ND_state side=0 enabled=1 blocked=\n")!=std::string::npos,"PLAN supported");
   if(mode=="magknight") {
    // Both stretched variants declare B789: a same-ICAO aircraft reload must
    // replace the model identity and CG-relative profile, including switch-back.
    for(const auto& id:{"B789","B78X","B788"}) {
     const auto model=std::filesystem::u8path(argv[4]).parent_path()/(std::string(id)+".acf");
     configure(argv[2],argv[3],model.u8string().c_str());set_icao(std::string(id)=="B78X"?"B789":id);
     message(0,106,nullptr);message(0,102,nullptr);wait(60);
     verify(report().find("MAGKNIGHT_"+std::string(id)+" experimental=1")!=std::string::npos,"aircraft reload replaces canonical model identity");
     const auto state=report();
     const auto start=state.find("OANS_switch side=0 visible=0");
     verify(start!=std::string::npos&&state.find(" overlay_available=1",start)<state.find('\n',start),"reloaded variant retains available display interface without switch");
    }
    // Invalid/missing profiles must clear old geometry, never reuse B788.
    const auto profile=package/"config/magknight/b78x.json";
    const auto original=read(profile);
    {std::ofstream f(profile);f<<"{}";}
    const auto model=std::filesystem::u8path(argv[4]).parent_path()/"B78X.acf";
    configure(argv[2],argv[3],model.u8string().c_str());set_icao("B789");
    message(0,106,nullptr);message(0,102,nullptr);wait(60);
    const auto failed=report();
    {std::ofstream f(profile);f<<original;}
    verify(failed.find("MAGKNIGHT_UNKNOWN experimental=1")!=std::string::npos&&failed.find("blocked=AIRCRAFT PROFILE UNAVAILABLE")!=std::string::npos,"broken B78X profile cannot fall back to B788");
    set_icao("A359");message(0,106,nullptr);message(0,102,nullptr);wait(60);
    verify(menu_enabled(menu("zoom_mode"))&&menu_enabled(menu("zoom_buttons"))&&
           menu_enabled(menu("zoom_wheel_all"))&&menu_checked(menu("zoom_wheel")),
           "leaving the 787 restores the saved wheel settings");
   }
   disable();stop();stop=nullptr;verify(resources()==0,"B788 stop releases resources");
   std::cout<<"PASS "<<mk_id<<" three-stage switch, both navigation panes, display gating, model profile and cleanup\n";
   FreeLibrary(plugin);FreeLibrary(mock);return 0;
  }
  if(mode=="a350-switch") {
   wait(60);
   const auto window_text=function<const char*(*)(int)>(mock,"MockWindowText");
   const auto verify_nd_button=[&] {
    menu_click(menu("route_plan"));const int route=visible_window("ToLiss OANS - Route Plan");
    verify(route>=0&&std::string(window_text(route)).find("Show on ND\n")!=std::string::npos,
           "supported aircraft offers both route actions");
   };
   verify_nd_button();
   set_icao("A359");message(0,102,nullptr);wait(2);open_planner_without_nd();
   set_icao("A35K");message(0,102,nullptr);wait(2);open_planner_without_nd();
   set_icao("A320");message(0,102,nullptr);wait(2);verify_nd_button();
   stop();stop=nullptr;verify(resources()==0,"stop releases resources");
   FreeLibrary(plugin);FreeLibrary(mock);return 0;
  }
  verify(read(package/"interfaces.txt").find("AIRCRAFT_IDENTIFICATION state=WAITING")!=std::string::npos,"identification is deferred beyond plugin start");
  if(mode.empty()||mode=="language") {
   const auto original=read(package/"config.ini");
   const auto label=function<const char*(*)(int)>(mock,"MockMenuLabel");
   const auto set_language=function<void(*)(int)>(mock,"MockSetLanguage");
   auto config_language=[&](const std::string& value) {
    std::istringstream input(original);std::string line,contents;
    while(std::getline(input,line))if(line.rfind("language=",0)!=0)contents+=line+"\n";
    std::ofstream out(package/"config.ini");out<<contents<<value;out.close();cmd("toliss_oans/reload");
   };
   for(const auto value:{"", "language=auto\n", "language=invalid\n"}) {
    for(int language=0;language<=11;++language) {
     set_language(language);config_language(value);
     verify(std::string(label(menu("settings")))==(language==10?"设置":"Setting"),"automatic language follows Chinese only; unknown and all others use English");
     verify(!menu_checked(menu("language_english"))&&!menu_checked(menu("language_chinese")),"automatic language leaves manual choices unselected");
    }
   }
   set_language(1);config_language("language=auto\n");
   verify(std::string(label(menu("extra_features")))=="Extra Features","extra features menu uses English label");
   verify(std::string(oans::menu_layout[menu("route_plan")].parent)=="extra_features"&&
          std::string(oans::menu_layout[menu("btv")].parent)=="extra_features","route planner and BTV are under extra features");
   const auto window_title=function<const char*(*)(int)>(mock,"MockWindowTitle");
   menu_click(menu("btv"));
   verify(visible_window("ToLiss OANS - BTV")==-1,"disabled BTV menu item does not open the window");
   dispatch_menu_item(menu("btv"));
   const int btv_window=visible_window("ToLiss OANS - BTV");
   verify(btv_window>=0&&focus()==-1,"BTV opens without taking keyboard focus");
   key('X');
   click_at(btv_window,200,190);
   verify(focus()==btv_window,"clicking a BTV field takes keyboard focus");
   click_at(btv_window,30,30);
   verify(focus()==-1,"BTV validation errors do not refocus the input");
   click_at(btv_window,200,190);
   click_at(btv_window,200,190,1);
   verify(focus()==-1,"right click releases BTV focus");
   menu_click(menu("route_plan"));
   const int route_window=visible_window("ToLiss OANS - Route Plan");
   verify(route_window>=0&&focus()==-1,"route planner opens without taking keyboard focus");
   const auto window_text=function<const char*(*)(int)>(mock,"MockWindowText");
   verify(std::string(window_title(route_window)).find("Route Plan")!=std::string::npos,"route title follows English simulator language");
   click_at(route_window,35,160);
   verify(focus()==route_window,"clicking the route field takes keyboard focus");
   click_at(btv_window,35,70);
   verify(focus()==-1,"clicking the other window's background blurs the route field");
   click_at(route_window,35,160);
   click_at(route_window,35,70);
   verify(focus()==-1,"clicking route window background blurs its field");
   click_at(route_window,35,160);
   key('[');key(13);
   verify(std::string(window_text(route_window)).find("Use one airport tag: [ICAO].")==std::string::npos,
          "Enter does not apply or validate the taxi route");
   click_at(route_window,35,100);
   verify(std::string(window_text(route_window)).find("Use one airport tag: [ICAO].")!=std::string::npos,"English input error is drawn");
   menu_click(menu("language_chinese"));
   verify(std::string(label(menu("extra_features")))=="额外功能"&&std::string(label(menu("btv")))=="BTV","extra features and BTV labels survive language switch");
   verify(std::string(window_title(route_window)).find("滑行路线规划")!=std::string::npos,"open route title switches immediately");
   const std::string chinese_route=window_text(route_window);
   for(const auto* caption:{"显示在 ND","规划","自动滑行","请使用一个机场标记：[ICAO]。","分隔符",
                           "[ZUCK] rw02l,b8-b a7 407","[ZUCK] ppos ... rw20l"})
    verify(chinese_route.find(caption)!=std::string::npos,std::string("route window draws Chinese caption: ")+caption);
   verify(read(package/"config.ini").find("language=chinese")!=std::string::npos,"Chinese choice persisted");
   verify(std::string(label(menu("settings")))=="设置"&&menu_checked(menu("language_chinese"))&&!menu_checked(menu("language_english")),"Chinese choice updates submenu labels and checks immediately");
   cmd("toliss_oans/reload");
   verify(std::string(label(menu("settings")))=="设置"&&menu_checked(menu("language_chinese")),"Chinese choice survives reload over English simulator");
   set_language(10);menu_click(menu("language_english"));cmd("toliss_oans/reload");
   verify(std::string(window_title(route_window)).find("Route Plan")!=std::string::npos&&
    std::string(window_text(route_window)).find("Use one airport tag: [ICAO].")!=std::string::npos,"open route and existing error switch back to English");
   click_at(route_window,50,160);key(8);key(27);
   click_at(btv_window,370,30);
   verify(std::string(label(menu("settings")))=="Setting"&&menu_checked(menu("language_english"))&&!menu_checked(menu("language_chinese")),"English overrides Chinese simulator and survives reload");
   verify(read(package/"config.ini").find("language=english")!=std::string::npos,"English choice persisted");
   verify(std::string(label(menu("language_english")))=="English"&&std::string(label(menu("language_chinese")))=="中文","language choice names remain recognizable");
   std::ofstream restore(package/"config.ini");restore<<original;restore.close();
   set_language(1);cmd("toliss_oans/reload");
   if(mode=="language") {
    disable();stop();stop=nullptr;verify(resources()==0,"language test releases resources");
    FreeLibrary(plugin);plugin=nullptr;FreeLibrary(mock);mock=nullptr;return 0;
   }
  }
  set("AirbusFBW/CaptMAPAvail",0,0);set("AirbusFBW/CoMAPAvail",0,0);set("AirbusFBW/TimeToAlign",0,480);wait(60);
  verify(report().find("OANS_POSITION ready=0 pending=1")!=std::string::npos,"cold cockpit cannot choose airport from simulator position");
  set("AirbusFBW/TimeToAlign",0,0);set("AirbusFBW/CaptMAPAvail",0,1);set("AirbusFBW/CoMAPAvail",0,1);
  set("sim/flightmodel/position/latitude",0,30);set("sim/flightmodel/position/longitude",0,120.012);cmd("toliss_oans/nearest");wait(100);
  verify(report().find("airport=ZTEST ")!=std::string::npos,"confirmed position loads fixture airport");
  if(mode=="btv") {
   scenario("native/btv/touchdown-and-brake-handoff");
   const auto text=function<const char*(*)(int)>(mock,"MockWindowText");
   const char* ground="sim/flightmodel2/gear/on_ground";
   const char* speed_ref="sim/flightmodel/position/groundspeed";
   const char* spoilers="sim/flightmodel2/wing/speedbrake1_deg";
   const char* brake_override="AirbusFBW/BrakePedalInputOverride";
   const char* left_brake="AirbusFBW/BrakePedalInputLeft";
   const char* right_brake="AirbusFBW/BrakePedalInputRight";
   const char* latitude="sim/flightmodel/position/latitude";
   set(latitude,0,31.002);set("sim/flightmodel/position/longitude",0,120);
   cmd("toliss_oans/nearest");wait(100);
   verify(report().find("airport=ZALT ")!=std::string::npos,"BTV fixture airport loaded");
   set("sim/time/sim_speed",0,1);set("sim/flightmodel/position/true_psi",0,0);
   set("AirbusFBW/ParkBrake",0,0);set(speed_ref,0,48);
   dispatch_menu_item(menu("btv"));const int panel=visible_window("ToLiss OANS - BTV");verify(panel>=0,"BTV opens when its handler is invoked for the test");
   click_at(panel,200,190);
   for(char c:std::string("ZALT\t18\tA1"))key(c);
   int l,t,r,b;geometry(panel,&l,&t,&r,&b);
   const auto arm=[&]{pointer(panel,1,l+60,b+30,0);};
   auto has_text=[&](const char* message){return std::string(text(panel)).find(message)!=std::string::npos;};
   const auto wait_for_btv_arm=[&] {
    for(int frame=0;frame<100&&!has_text("10 kt at 60 m");++frame)wait(1);
    verify(has_text("10 kt at 60 m"),std::string("BTV is armed: ")+text(panel));
   };
   const auto has_brakes=[&] {return get(brake_override,0)==1&&get(left_brake,0)>0&&get(right_brake,0)==get(left_brake,0);};
   const auto released=[&] {return get(brake_override,0)==0&&get(left_brake,0)==0&&get(right_brake,0)==0;};
   set(ground,0,1);arm();verify(has_text("in the air")&&released(),std::string("BTV cannot arm on ground: ")+text(panel));
   set(ground,0,0);set("AirbusFBW/AutoBrkLo",0,1);arm();
   verify(has_text("autobrake OFF")&&released(),"native autobrake blocks BTV");
   set("AirbusFBW/AutoBrkLo",0,0);arm();verify(has_text("10 kt at 60 m")&&released(),"valid BTV arm stays hands-off in flight");
   set("AirbusFBW/CaptMAPAvail",0,0);set("AirbusFBW/CoMAPAvail",0,0);advance(.025f);
   verify(has_text("Waiting for aircraft position")&&released(),"airborne position loss preserves BTV arm without using brakes");
   set("AirbusFBW/CaptMAPAvail",0,1);advance(.025f);
   verify(has_text("10 kt at 60 m")&&released(),"BTV resumes after airborne position recovers");
   set(latitude,0,31.007);
   set("sim/flightmodel/position/true_psi",0,180);set(ground,1,1);advance(.025f);
   verify(has_text("Check runway and touchdown")&&released(),"opposite-direction touchdown cannot acquire brakes");
   set(ground,1,0);set("sim/flightmodel/position/true_psi",0,0);arm();
   wait_for_btv_arm();
   set("AirbusFBW/CaptMAPAvail",0,0);set(ground,1,1);advance(.025f);
   verify(has_text("Aircraft position unavailable")&&released(),std::string("position loss at touchdown releases BTV: ")+text(panel));
   set("AirbusFBW/CaptMAPAvail",0,1);set("AirbusFBW/CoMAPAvail",0,1);
   set(ground,1,0);set("sim/flightmodel/position/true_psi",0,0);arm();
   wait_for_btv_arm();
   set(ground,1,1);set(ground,2,1);wait(9);verify(released(),"main-gear touchdown alone cannot brake");
   set(ground,0,1);wait(2);verify(released(),"nose-gear touchdown without spoilers cannot brake");
   set(spoilers,0,45);wait(2);verify(has_brakes(),"rollout acquires and writes symmetric ToLiss brakes");
   cmd("sim/flight_controls/brakes_regular");verify(released()&&has_text("Manual braking"),"manual brake command releases override");

   scenario("native/btv/exit-speed-with-brake-lag");
   for(int gear=0;gear<3;++gear)set(ground,gear,0);
   set(latitude,0,31.002);arm();verify(has_text("10 kt at 60 m"),"BTV can rearm on approach");
   for(int gear=0;gear<3;++gear)set(ground,gear,1);
   constexpr double metres_per_degree=111194.9266,dt=.025;
   const double target=.010*metres_per_degree-60;
   double station=.002*metres_per_degree,speed=48,applied=0;
   for(int frame=0;frame<3200&&!has_text("BTV complete")&&!has_text("target missed");++frame) {
    set(latitude,0,31+station/metres_per_degree);set(speed_ref,0,speed);
    set("AirbusFBW/TotLeftBrake",0,applied);set("AirbusFBW/TotRightBrake",0,applied);
    advance(dt);
    applied+=dt/(.22+dt)*(get(left_brake,0)-applied);
    speed-=dt*(.23+4.8*applied);station+=dt*speed;
   }
   verify(has_text("BTV complete")&&released()&&station<=target+1&&speed<=10*.514444444444,
          std::string("BTV reached 10 kt by the 60 m point and released. Station ")+
          std::to_string(station)+", m/s "+std::to_string(speed)+"; "+text(panel));

   scenario("native/btv/painted-taxi-handoff");
   const char* steering_override="AirbusFBW/TillerInputOverride";
   set("sim/aircraft/overflow/acf_gear_steers",0,1);set("sim/aircraft/parts/acf_gear_znodef",0,-7);
   set("sim/aircraft/parts/acf_gear_znodef",1,8);set("sim/aircraft/parts/acf_gear_znodef",2,8);
   set("sim/aircraft/engine/acf_num_engines",0,2);
   for(int i:{0,1}) {
    set("sim/flightmodel2/engines/engine_is_burning_fuel",i,1);
    set("sim/flightmodel2/engines/N1_percent",i,25);
   }
   set("sim/flightmodel/position/psi",0,0);set(steering_override,0,0);
   auto enter_route=[&](const std::string& query) {
    menu_click(menu("route_plan"));const int route=visible_window("ToLiss OANS - Route Plan");
    verify(route>=0,"route planner opens for handoff");
    click_at(route,35,160);
    function<void(*)(int,int,int)>(mock,"MockKeyFlags")('a',4,0x41);
    for(char c:query)key(c);
    verify(std::string(text(route)).find("ACTIVE ZALT")==std::string::npos,"handoff route text remains unapplied");
    dispatch_menu_item(menu("btv"));
   };
   const auto arm_taxi=[&]{pointer(panel,1,l+230,b+30,0);};
   auto in_air=[&] {
    for(int gear=0;gear<3;++gear)set(ground,gear,0);
    set(speed_ref,0,48);
   };
   auto arm_btv=[&] {arm();verify(has_text("10 kt at 60 m"),"BTV armed again");};
   auto land_at_target=[&](bool reverse=false) {
    set(latitude,0,31+target/metres_per_degree);set(speed_ref,0,9.9*.514444444444);
    set("sim/flightmodel2/engines/thrust_reverser_deploy_ratio",0,reverse?.5:0);
    for(int gear=0;gear<3;++gear)set(ground,gear,1);
    advance(.025f);
   };
   in_air();enter_route("RW36-A1");arm_btv();arm_taxi();
   verify(has_text("matching the airport, runway and exit"),"reciprocal runway draft cannot arm taxi");
   land_at_target();
   verify(released()&&get(steering_override,0)==0,"reciprocal runway never chains to taxi");
   in_air();enter_route("RW18-A1");arm_btv();land_at_target();
   verify(released()&&get(steering_override,0)==0&&has_text("BTV complete"),"BTV alone never hands over despite a matching draft");
   in_air();arm_taxi();verify(has_text("Disarm Auto Taxi"),"matching draft can arm taxi first");land_at_target();
   verify(released()&&get(steering_override,0)==0&&!has_text("Disarm Auto Taxi"),"taxi alone never takes over and expires on landing");
   const char* reverse_ratio="sim/flightmodel2/engines/thrust_reverser_deploy_ratio";
   const char* thrust_lever="sim/flightmodel/engine/ENGN_thro";
   in_air();arm_taxi();arm_btv();land_at_target(true);
   wait(25);
   verify(released()&&get(steering_override,0)==0&&has_text("Waiting for handoff"),"reverse prevents handoff while deployed");
   set(reverse_ratio,0,0);
   set(thrust_lever,0,.20);set(thrust_lever,1,.36);wait(25);
   verify(released()&&get(steering_override,0)==0,"either lever above 35 percent prevents handoff");
   set(thrust_lever,1,.35);wait(20);
   verify(released()&&get(steering_override,0)==0,"first clear sample does not count preceding time");
   wait(1);verify(get(steering_override,0)==1&&has_text("Auto taxi engaged"),"two seconds with reverse stowed and both levers at or below 35 percent permit handoff");
   wait(2);verify(get(steering_override,0)==1,"non-idle levers within the handoff limit do not immediately cancel taxi");
   set(thrust_lever,0,0);set(thrust_lever,1,0);advance(.025f);
   verify(get(steering_override,0)==1,"returning the levers to idle preserves taxi");
   set(thrust_lever,0,.10);advance(.025f);
   verify(released()&&get(steering_override,0)==0,"advancing a lever from idle returns taxi control to the pilot");
   set(thrust_lever,0,0);

   in_air();arm_taxi();arm_btv();land_at_target(true);wait(82);
   set(reverse_ratio,0,0);wait(25);
   verify(released()&&get(steering_override,0)==0&&has_text("handoff timed out"),"the stable interval must finish inside ten seconds");
   for(int axis:{37,73}) {
    in_air();arm_btv();arm_taxi();
    set("sim/joystick/joy_mapped_axis_avail",axis,1);
    set("sim/joystick/joy_mapped_axis_value",axis,-.20);
    land_at_target();wait(25);
    verify(released()&&get(steering_override,0)==0&&has_text("Waiting for handoff"),
           "a held tiller axis keeps the pilot in control");
    set("sim/joystick/joy_mapped_axis_value",axis,0);wait(12);
    set("sim/joystick/joy_mapped_axis_value",axis,.2);wait(1);
    set("sim/joystick/joy_mapped_axis_value",axis,0);wait(20);
    verify(released()&&get(steering_override,0)==0,"steering interrupts and resets the two-second interval");
    wait(1);verify(get(steering_override,0)==1,"two seconds after the last steering input permit handoff");
    cmd("sim/flight_controls/brakes_regular");
   }
   in_air();arm_btv();arm_taxi();enter_route("[ZALT] RW18-A1");
   verify(!has_text("Disarm Auto Taxi"),"editing the unapplied route revokes taxi consent");
   arm_taxi();verify(has_text("Disarm Auto Taxi"),"modified matching draft can rearm taxi");
   land_at_target();wait(21);
   verify(get(brake_override,0)==1&&get(steering_override,0)==1&&has_text("Auto taxi engaged"),
          std::string("matching BTV transfers to rolling auto taxi: ")+text(panel));
   set("ckpt/tillerComm",0,.20);advance(.025f);
   verify(get(steering_override,0)==1,"cockpit tiller indication can follow the override without disengaging");
   set("sim/joystick/joy_mapped_axis_value",37,.20);advance(.025f);
   verify(released()&&get(steering_override,0)==0,"mapped pilot tiller immediately returns control to the pilot");
   set("ckpt/tillerComm",0,0);
   set("sim/joystick/joy_mapped_axis_value",37,0);advance(.025f);
   verify(get(steering_override,0)==0,"centering the mapped tiller does not restart auto taxi");
   in_air();arm_btv();arm_taxi();land_at_target();wait(21);
   verify(get(steering_override,0)==1,"a new handoff can be armed after steering takeover");
   cmd("sim/flight_controls/brakes_regular");
   verify(released()&&get(steering_override,0)==0,"manual braking disengages after handoff as well");
   stop();stop=nullptr;verify(resources()==0,"BTV test releases resources");
   FreeLibrary(plugin);plugin=nullptr;FreeLibrary(mock);mock=nullptr;return 0;
  }
  const bool zibo_taxi=mode=="auto-taxi-zibo";
  const bool magknight_taxi=mode=="auto-taxi-magknight";
  if(mode=="auto-taxi"||toliss_taxi||zibo_taxi||magknight_taxi) {
   if(zibo_taxi) {
    const auto model=std::filesystem::u8path(argv[3])/"taxi-zibo.acf";
    {std::ofstream f(model);f<<"P acf/_studio Laminar Research modified by Zibo and Twkster\nP acf/_ICAO B738\nP acf/_cgZ 59.5\nP _gear/0/_gear_z 13.59\n";}
    configure(argv[2],argv[3],model.u8string().c_str());
    set_icao("B738");message(0,106,nullptr);message(0,102,nullptr);
    set("laminar/B738/EFIS_control/capt/map_mode_pos",0,2);
    set("laminar/B738/EFIS_control/fo/map_mode_pos",0,2);
   }
   if(magknight_taxi) {
    const auto model=std::filesystem::u8path(argv[3])/"taxi-magknight.acf";
    {std::ofstream f(model);f<<"P acf/_ICAO B789\nP acf/_author Magknight\nP acf/_name Magknight 787-9 Aviators XP12\nPANEL_2D_BEGIN\n";}
    configure(argv[2],argv[3],model.u8string().c_str());
    set_icao("B789");
    set("aero787/cockpit/mfd/defaultNavDisplays",0,1);
    set("aero787/nav/irs/aligned",0,1);
    set("aero787/cockpit/lights/inbdDisplayR",0,5);
    set("aero787/cockpit/lights/inbdDisplayL",0,5);
    set("sim/cockpit2/EFIS/map_range_nm",0,5);
    set("sim/cockpit2/EFIS/map_mode",0,2);
    message(0,106,nullptr);message(0,102,nullptr);
   }
   const auto window_text=function<const char*(*)(int)>(mock,"MockWindowText");
   set("sim/flightmodel2/gear/on_ground",0,1);set("sim/flightmodel2/gear/on_ground",1,1);
   set("sim/aircraft/overflow/acf_gear_steers",0,1);set("sim/aircraft/parts/acf_gear_znodef",0,-7);
   set("sim/aircraft/parts/acf_gear_znodef",1,8);set("sim/aircraft/gear/acf_nw_steerdeg1",0,60);
   set("sim/aircraft/engine/acf_num_engines",0,2);set("sim/flightmodel2/engines/engine_is_burning_fuel",0,1);
   set("sim/flightmodel2/engines/engine_is_burning_fuel",1,1);
   const char* n1="sim/flightmodel2/engines/N1_percent";
   set(n1,0,20);set(n1,1,35);
   set("sim/time/sim_speed",0,1);set("sim/flightmodel/position/groundspeed",0,0);
   set("sim/flightmodel/position/latitude",0,30.0007);set("sim/flightmodel/position/longitude",0,120.02015);
   set("sim/flightmodel/position/psi",0,190);
   if(zibo_taxi||magknight_taxi) {
    wait(60);
    const std::string backend=magknight_taxi?"magknight":"zibo";
    verify(report().find("AIRCRAFT_BACKEND id="+backend)!=std::string::npos,"Taxi fixture selects the "+backend+" backend");
   }
   if(magknight_taxi) {
    cmd("toliss_oans/nearest");wait(100);
    const std::string diagnostic=report();
    const auto position=diagnostic.find("OANS_POSITION ready=1");
    verify(position!=std::string::npos&&diagnostic.substr(position,diagnostic.find('\n',position)-position).find("airport=ZTEST ")!=std::string::npos,
           "Magknight taxi selects the fixture airport");
   }
   menu_click(menu("route_plan"));const int route_window=visible_window("ToLiss OANS - Route Plan");
   verify(route_window>=0,"auto taxi controls are in the route window");
   click_at(route_window,35,160);
   for(char c:std::string("ppos ... rw09"))key(c);
   click_at(route_window,310,100);
   const std::string planned=window_text(route_window);
   verify(planned.find("PPOS A1 RW09")!=std::string::npos,
          "Plan replaces the gap in the route field: "+planned);
   verify(std::string(window_text(route_window)).find("ACTIVE ZTEST")==std::string::npos,"fixture taxi route is only typed");
   int l,t,r,b;geometry(route_window,&l,&t,&r,&b);
   const auto toggle=[&]{pointer(route_window,1,l+500,b+100,0);};
   const char* stock_brake="sim/operation/override/override_toe_brakes";
   const char* stock_thrust="sim/operation/override/override_throttles";
   const char* brake_override=toliss_taxi?"AirbusFBW/BrakePedalInputOverride":zibo_taxi?"laminar/B738/toe_brake_override":stock_brake;
   const char* steer_override=toliss_taxi?"AirbusFBW/TillerInputOverride":zibo_taxi?"laminar/B738/nosewheel_steer_override":"sim/operation/override/override_wheel_steer";
   const char* thrust_override=zibo_taxi?"laminar/B738/throttle_override":stock_thrust;
   const char* brake=toliss_taxi?"AirbusFBW/BrakePedalInputLeft":"sim/cockpit2/controls/left_brake_ratio";
   const char* thrust=toliss_taxi?"AirbusFBW/throttle_input":"sim/flightmodel/engine/ENGN_thro_use";
   const char* park=toliss_taxi?"AirbusFBW/ParkBrake":zibo_taxi?"laminar/B738/parking_brake_pos":"sim/flightmodel/controls/parkbrake";
   const char* stock_steer="sim/operation/override/override_wheel_steer";
   const double stock_override=toliss_taxi||magknight_taxi?1:0;
   set(thrust_override,0,stock_override);set(stock_steer,0,stock_override);
   set(brake_override,0,0);set(park,0,1);
   if(zibo_taxi)for(const char* name:{stock_steer,stock_brake,stock_thrust})set(name,0,1);
   const auto own=[&](bool engaged) {
    return get(brake_override,0)==engaged&&get(steer_override,0)==(magknight_taxi||engaged)&&
        get(thrust_override,0)==(toliss_taxi||magknight_taxi||engaged)&&get(stock_steer,0)==(toliss_taxi||zibo_taxi||magknight_taxi||engaged)&&
        (!zibo_taxi||(get(stock_brake,0)==1&&get(stock_thrust,0)==1));
   };
   toggle();verify(get(brake_override,0)==0&&get(park,0)==1&&
    std::string(window_text(route_window)).find("below 35%")!=std::string::npos,"high N1 leaves parking brake set");
   set(n1,1,22);
   if(zibo_taxi) {
    set(thrust_override,0,1);toggle();
    verify(get(steer_override,0)==0&&get(brake_override,0)==0&&get(thrust_override,0)==1&&get(park,0)==1,
           "an occupied Zibo override prevents takeover without clearing external control");
    set(thrust_override,0,0);
   }
   set("sim/joystick/joy_mapped_axis_avail",6,1);set("sim/joystick/joy_mapped_axis_value",6,.5);
   toggle();verify(get(brake_override,0)==0&&get(park,0)==1,"held toe brake also prevents parking release");
   set("sim/joystick/joy_mapped_axis_value",6,0);
   set("sim/joystick/joy_mapped_axis_avail",37,1);set("sim/joystick/joy_mapped_axis_value",37,.2);
   toggle();verify(own(false)&&get(park,0)==1,"held tiller prevents manual auto taxi start and parking release");
   set("sim/joystick/joy_mapped_axis_value",37,.03);
   set("sim/joystick/joy_mapped_axis_avail",3,1);
   set("sim/joystick/joy_mapped_axis_value",3,.5);
   set("sim/cockpit2/controls/yoke_heading_ratio",0,.5);
   toggle();verify(own(true)&&get(brake,0)==1&&get(thrust,0)==0,
    std::string("auto taxi owns controls only after activation; window text: ")+window_text(route_window));
   if(zibo_taxi) {
    // Zibo clears these between flight loops while its simulator overrides stay set.
    set(steer_override,0,0);set(brake_override,0,0);set(brake,0,0);
    advance(.025f);
    verify(own(true)&&get(brake,0)==1&&get(thrust,0)==0,"Zibo reacquires the frame inputs and holds the brakes during parking release");
    set(steer_override,0,0);set(brake_override,0,0);set(thrust_override,0,0);
    advance(.025f);
    verify(own(true)&&get(thrust,0)>0,"Zibo renews the frame inputs while driving");
   }
   else {
   if(magknight_taxi)set(brake_override,0,0);
   advance(.025f);
   verify(own(true)&&get(park,0)==toliss_taxi&&get(brake,0)==1&&get(thrust,0)==0,
          "parking release keeps pedal hold and idle thrust");
   if(toliss_taxi)advance(.025f);
   advance(.025f);
   }
   verify(get(park,0)==0&&get(thrust,0)>0&&get(brake,0)==0,"active auto taxi writes thrust after parking release");
   verify(std::string(window_text(route_window)).find("Joining taxiway")!=std::string::npos,"off-centre PPOS begins with low-speed forward capture");
   verify(std::string(window_text(route_window)).find("ACTIVE ZTEST")==std::string::npos,"taxi does not put the route on the ND");
   click_at(route_window,35,100);
   verify(focus()==-1,"applying a route with the button leaves the input unfocused");
   const std::string active_buttons=window_text(route_window);
   verify(own(true)&&active_buttons.find("ACTIVE ZTEST")!=std::string::npos&&
          active_buttons.find("Stop show")!=std::string::npos&&active_buttons.find("Stop taxi")!=std::string::npos,
          "applying to the ND during taxi leaves execution active");
   click_at(route_window,35,100);
   const std::string hidden_route=window_text(route_window);
   verify(own(true)&&hidden_route.find("Show on ND")!=std::string::npos&&hidden_route.find("Route hidden from ND.")!=std::string::npos,
          "hiding the route on the ND leaves auto taxi active");
   click_at(route_window,35,100);
   verify(std::string(window_text(route_window)).find("ACTIVE ZTEST")!=std::string::npos,"the ND toggle preserves the route input");
   toggle();advance(.025f);verify(get(brake,0)==1&&std::string(window_text(route_window)).find("Click Stop taxi again to release brakes.")!=std::string::npos,"stop holds the brakes and shows the release instruction");
   toggle();verify(get(brake,0)==0&&own(false),"release hands controls back");
   const auto type_route=[&](const std::string& draft) {
    click_at(route_window,35,160);
    function<void(*)(int,int,int)>(mock,"MockKeyFlags")('a',4,0x41);
    for(char c:draft)key(c);
   };
   type_route("RW09 A1 TOUT");
   set("sim/flightmodel/position/longitude",0,120.02);
   set("sim/flightmodel/position/psi",0,0);
   toggle();
   verify(own(true),std::string("a listed route can start from an aligned position midway along it: ")+window_text(route_window));
   toggle();advance(.025f);toggle();
   verify(own(false),"stopping the resumed route returns control");
   set("sim/flightmodel/position/longitude",0,120.02015);
   set("sim/flightmodel/position/psi",0,190);
   type_route("PPOS-NOSUCHTAXIWAY-RW09");toggle();
   verify(own(false)&&std::string(window_text(route_window)).find("ACTIVE ZTEST")!=std::string::npos,
          "an invalid draft cannot start the earlier ND route");
   type_route("PPOS-A1-RW09");
   toggle();verify(get(brake_override,0)==1,"auto taxi can be rearmed");
   set(n1,1,34);advance(.025f);
   verify(get(thrust,0)==0&&own(true),"N1 governor cuts thrust before reaching 35 percent");
   set(n1,1,35);advance(.025f);
   verify(get(brake,0)==1&&std::string(window_text(route_window)).find("N1 reached 35%")!=std::string::npos,"N1 limit triggers braking and hold");
   toggle();set(n1,1,22);toggle();advance(.025f);
   verify(get(thrust,0)>0,"parking brake test starts while automatic thrust is active");
   set(park,0,1);advance(.025f);
   verify(get(park,0)==1&&own(false)&&get(thrust,0)==0&&
    std::string(window_text(route_window)).find("Parking brake set. Auto taxi off.")!=std::string::npos,"parking brake turns auto taxi off without altering parking brake");
   set(park,0,0);advance(.025f);verify(own(false),"releasing parking brake does not restart auto taxi");
   toggle();advance(.025f);set("sim/joystick/joy_mapped_axis_value",6,.5);advance(.025f);
   verify(own(false)&&get(thrust,0)==0&&std::string(window_text(route_window)).find("Manual braking")!=std::string::npos,
    "mapped toe brake disengages auto taxi");
   set("sim/joystick/joy_mapped_axis_value",6,0);advance(.025f);
   verify(own(false),"releasing the toe brake does not restart auto taxi");
   set("sim/flightmodel/position/groundspeed",0,16);
   toggle();verify(own(false),"above 30 kt manual engagement leaves controls alone");
   set("sim/flightmodel/position/groundspeed",0,3);
   toggle();verify(own(true)&&get(brake,0)==0,"rolling engagement skips the stationary brake hold");
   cmd("sim/flight_controls/brakes_regular");
   verify(own(false),"pilot braking cancels a rolling engagement");
   set("sim/flightmodel/position/groundspeed",0,0);
   toggle();advance(.025f);cmd("sim/flight_controls/brakes_regular");
   verify(own(false)&&get(thrust,0)==0,"brake key disengages before the pilot command executes");
   function<void*(*)(const char*)>(mock,"XPLMFindCommand")("sim/flight_controls/rudder_lft");
   toggle();advance(.025f);cmd("sim/flight_controls/rudder_lft");
   verify(own(true),"rudder key leaves auto taxi engaged");
   if(magknight_taxi) {
    set(stock_steer,0,0);set(brake_override,0,0);set(brake,0,1);advance(.025f);
    verify(get(brake_override,0)==0&&get(brake,0)==0&&get(stock_steer,0)==0&&get(stock_thrust,0)==1,
           "Magknight disengages when the aircraft drops steering authority and leaves its throttle override set");
    set(stock_steer,0,1);
    toggle();advance(.025f);
    verify(own(true),"Magknight can rearm after steering authority returns");
   }
   cmd("sim/flight_controls/brakes_regular");
   function<void(*)()>(mock,"MockInhibitParkingRelease")();
   set(park,0,1);toggle();verify(own(true)&&get(brake,0)==1,"failed release starts with the brakes held");
   for(int i=0;i<17;++i) {
    advance(.1f);verify(get(thrust,0)==0,"no throttle while parking release is pending");
   }
   verify(own(false)&&get(park,0)==1&&std::string(window_text(route_window)).find("did not release")!=std::string::npos,
    "failed parking release returns control with the parking brake still set");
   set(park,0,0);
   toggle();verify(get(brake_override,0)==1,"manual activation remains available");
   disable();verify(own(false),"disable releases auto taxi overrides");
   stop();stop=nullptr;verify(resources()==0,"auto taxi test releases resources");
   FreeLibrary(plugin);plugin=nullptr;FreeLibrary(mock);mock=nullptr;return 0;
  }
  const auto expected=mode=="reuse"?"Building source: reused DSF cache":mode=="osm"?"Building fallback: reused cached OSM data":"Building source: extracted runtime scenery DSF:";
  verify(read(package/"diagnostics.log").find(expected)!=std::string::npos,"actual worker selects expected building source");
  if(!mode.empty()){
   verify(read(package/"diagnostics.log").find("downloaded and cached OSM")==std::string::npos,"offline cache workflow never downloads");
   disable();stop();stop=nullptr;verify(resources()==0,"cache workflow stops workers and callbacks");
   FreeLibrary(plugin);plugin=nullptr;FreeLibrary(mock);mock=nullptr;return 0;
  }

  scenario("native/mcdu-capture-restoration-no-writes");
  verify(menu_checked(menu("detail_medium")),"detail quality defaults to medium");
  const char* detail_ids[]={"detail_ultra","detail_max","detail_xhigh","detail_high","detail_medium","detail_low"};
  const char* detail_values[]={"ultra","max","xhigh","high","medium","low"};
  for(int quality=0;quality<6;++quality) {
   menu_click(menu(detail_ids[quality]));
   verify(read(package/"config.ini").find(std::string("detail_quality=")+detail_values[quality])!=std::string::npos,"detail quality is saved");
   cmd("toliss_oans/reload");
   for(int other=0;other<6;++other)verify(bool(menu_checked(menu(detail_ids[other])))==(other==quality),"detail quality is exclusive and survives reload");
  }
  menu_click(menu("detail_medium"));
  set("AirbusFBW/ECAMFlightPhase",0,2);
  if(!menu_checked(menu("mcdu2_full_open")))menu_click(menu("mcdu2_full_open"));
  auto fms_page=function<const char*(*)()>(mock,"MockFmsPage");
  const auto before=std::string(fms_page());wait(90);
  verify(report().find("origin=ZUCK departure_runway=02L destination=ZUUU arrival_runway=02L")!=std::string::npos&&std::string(fms_page())==before,"real byte DataRefs publish plan and restore original page");
  verify(writes()==0,"FMS navigation never writes aircraft controls");
  cmd("AirbusFBW/MCDU2Fpln");cmd("AirbusFBW/MCDU2LSK6R");wait(140);
  verify(read(package/"diagnostics.log").find("trigger detect F-PLN LSK6R success")!=std::string::npos,"full open retains existing key-triggered capture");
  cmd("AirbusFBW/MCDU2Data");cmd("AirbusFBW/MCDU2LSK4L");wait(60);

  set("sim/cockpit2/switches/beacon_on",0,0);
  set("sim/cockpit2/switches/landing_lights_switch",0,0);
  set("AirbusFBW/ECAMFlightPhase",0,6);
  menu_click(menu("mcdu2_with_light"));wait(60);
  verify(menu_checked(menu("mcdu2_with_light"))&&!menu_checked(menu("mcdu2_full_open"))&&!menu_checked(menu("mcdu2_full_close")),"three MCDU modes are mutually exclusive");
  verify(read(package/"config.ini").find("fms_mcdu2_sampling=2")!=std::string::npos,"light mode persists");
  cmd("toliss_oans/reload");wait(60);
  verify(menu_checked(menu("mcdu2_with_light"))&&report().find("FMS_LIGHT mode=1")!=std::string::npos,"light mode survives config reload");
  auto count_text=[](const std::string& s,const std::string& key){size_t n=0,pos=0;while((pos=s.find(key,pos))!=std::string::npos){++n;pos+=key.size();}return n;};
  const auto light_log=[&](){return read(package/"diagnostics.log");};
  verify(light_log().find("light detect")==std::string::npos,"no read until a rising edge");
  const auto automatic_before=count_text(light_log(),"auto detect try ");
  set("AirbusFBW/ECAMFlightPhase",0,2);wait(650);
  verify(count_text(light_log(),"auto detect try ")==automatic_before&&report().find("observed=0")!=std::string::npos,"With light disables phase/engine automatic capture");
  auto check_light_keys=[&](const std::string& prefix,const char* init_key,const char* fpln_key,const char* sec_key) {
    const auto direct_before=count_text(light_log(),"direct detect ");
    const auto trigger_before=count_text(light_log(),"trigger detect ");
    const auto keys=[&](const std::string& key){cmd((prefix+key).c_str());};
    keys(init_key);keys("LSK1R");keys("LSK2L");wait(70);
    keys(fpln_key);keys("LSK6R");keys(sec_key);keys("LSK4L");wait(100);
    verify(count_text(light_log(),"direct detect ")==direct_before+2&&count_text(light_log(),"trigger detect ")==trigger_before,"With light retains INIT detection while suppressing F-PLN and SEC triggers");
  };
  check_light_keys("AirbusFBW/MCDU1","Init","Fpln","SecFpln");
  check_light_keys("AirbusFBW/MCDU2","Init","Fpln","SecFpln");
  cmd("AirbusFBW/MCDU2Data");cmd("AirbusFBW/MCDU2LSK4L");wait(60);
  verify(report().find("observed=1")!=std::string::npos&&light_log().find("direct detect MCDU2 INIT LSK1R success")!=std::string::npos&&light_log().find("direct detect MCDU2 INIT LSK2L success")!=std::string::npos,"INIT FROM/TO and ALTN publish data in With light without background capture");
  set("AirbusFBW/ECAMFlightPhase",0,6);

  set("sim/cockpit2/switches/beacon_on",0,1);wait(160);
  verify(light_log().find("light detect beacon try 1 success")!=std::string::npos,"beacon edge captures even outside full-open phase gating");
  const auto beacon_count=count_text(light_log(),"light detect beacon try 1\n");wait(100);
  verify(count_text(light_log(),"light detect beacon try 1\n")==beacon_count,"steady beacon does not retrigger");
  auto light_text=function<void(*)(const char*,const char*)>(mock,"MockSetData");
  light_text("AirbusFBW/MCDU2spw","BUSY");
  set("sim/cockpit2/switches/landing_lights_switch",0,1);wait(60);
  verify(light_log().find("light detect landing")==std::string::npos,"one landing light ON does not trigger");
  set("sim/cockpit2/switches/landing_lights_switch",1,1);wait(220);
  verify(light_log().find("light detect landing try 3 fail")!=std::string::npos&&light_log().find("light detect landing try 4")==std::string::npos,"landing edge permits exactly two retries when scratchpad blocks capture");
  light_text("AirbusFBW/MCDU2spw","");
  set("sim/cockpit2/switches/landing_lights_switch",1,0);wait(60);
  set("sim/cockpit2/switches/landing_lights_switch",1,1);wait(60);
  verify(light_log().find("light detect landing try 1 success")==std::string::npos,"one landing switch OFF then ON does not rearm");
  set("sim/cockpit2/switches/landing_lights_switch",0,0);
  set("sim/cockpit2/switches/landing_lights_switch",1,0);wait(60);
  set("sim/cockpit2/switches/landing_lights_switch",0,1);wait(60);
  set("sim/cockpit2/switches/landing_lights_switch",1,1);wait(160);
  verify(light_log().find("light detect landing try 1 success")!=std::string::npos,"new landing edge can capture after exhausted retries");
  verify(writes()==0&&std::string(fms_page())==before,"light capture restores page and never writes aircraft controls");
  set("AirbusFBW/ECAMFlightPhase",0,2);
  menu_click(menu("mcdu2_full_close"));advance(.1f);
  auto init=function<void(*)(int,const char*,const char*,const char*)>(mock,"MockFmsInit");
  for(int unit:{1,2}){
   scenario(std::string("native/direct-init/")+std::to_string(unit));
   cmd(("AirbusFBW/MCDU"+std::to_string(unit)+"Init").c_str());init(unit,"ZBAA","ZSSS","ZSPD");
   const auto page=std::string(fms_page());cmd(("AirbusFBW/MCDU"+std::to_string(unit)+"LSK1R").c_str());advance(.1f);
   wait(70);
   verify(report().find("destination=ZSSS")!=std::string::npos&&report().find("alternate=ZSPD ")!=std::string::npos,"INIT R1 alone also captures alternate");
   init(unit,"ZUCK","ZUUU","ZALT");
   cmd(("AirbusFBW/MCDU"+std::to_string(unit)+"LSK2L").c_str());advance(.1f);wait(70);
   const auto r=report();verify(r.find("origin=ZUCK departure_runway= destination=ZUUU arrival_runway=")!=std::string::npos&&r.find("alternate=ZALT ")!=std::string::npos&&std::string(fms_page())==page&&!menu_checked(menu("mcdu2_full_open")),"direct INIT reads operated side with automation OFF and without delayed page changes");
  }

  scenario("native/lr-backend-replacement");
  auto provider=function<void(*)(int)>(mock,"MockAircraftProvider");auto icao=function<void(*)(const char*)>(mock,"MockAircraftIcao");
  const auto lr_model=std::filesystem::u8path(argv[3])/"pruned-lr.acf";
  {std::ofstream f(lr_model);f<<"P acf/_studio Laminar Research\nP acf/_ICAO A333\nP acf/_cgZ 97\nP _gear/0/_gear_z 21.86\n";}
  menu_click(menu("mcdu2_full_open"));advance(.1f);
  function<void(*)()>(mock,"MockLrFms")();
  configure(argv[2],argv[3],lr_model.u8string().c_str());provider(0);icao("A333");message(0,106,nullptr);message(0,102,nullptr);wait(60);
  verify(report().find("AIRCRAFT_BACKEND id=lr")!=std::string::npos&&observers("AirbusFBW/")==0&&observers("sim/FMS")>0,"new backend removes previous aircraft key observers");

  set("laminar/A333/nd1/display_state",0,3);
  menu_click(menu("mcdu2_with_light"));wait(60);
  const auto lr_auto_before=count_text(light_log(),"auto detect try ");
  set("laminar/A333/data/flight_phase",0,2);wait(650);
  verify(count_text(light_log(),"auto detect try ")==lr_auto_before,"LR With light also disables phase automatic capture");
  for(int unit:{1,2}) {
    const auto direct_before=count_text(light_log(),"direct detect ");
    const auto trigger_before=count_text(light_log(),"trigger detect ");
    const auto prefix="sim/FMS"+std::to_string(unit)+"/";
    cmd((prefix+"index").c_str());
    const auto init_text=function<void(*)(const char*,const char*)>(mock,"MockSetData");
    const auto row_prefix="sim/cockpit2/radios/indicators/fms_cdu"+std::to_string(unit)+"_text_line";
    for(const auto& row:std::vector<std::pair<int,const char*>>{{0,"INIT"},{1,"CO RTE FROM/TO"},{2,"ZBAA/ZSSS"},{3,"ALTN/CO RTE"},{4,"ZSPD/----------"}})
      init_text((row_prefix+std::to_string(row.first)).c_str(),row.second);
    cmd((prefix+"ls_1r").c_str());cmd((prefix+"ls_2l").c_str());wait(70);
    for(const char* suffix:{"fpln","ls_6r","sec_fpln","ls_4l"})cmd((prefix+suffix).c_str());
    wait(100);
    verify(count_text(light_log(),"direct detect ")==direct_before+2&&count_text(light_log(),"trigger detect ")==trigger_before,"LR With light retains INIT detection while suppressing F-PLN and SEC triggers");
  }
  verify(report().find("destination=ZSSS")!=std::string::npos&&light_log().find("direct detect MCDU2 INIT LSK2L success")!=std::string::npos,"LR INIT data remains available in With light");
  cmd("sim/FMS2/data");cmd("sim/FMS2/ls_4l");wait(60);
  set("sim/cockpit2/switches/beacon_on",0,0);wait(60);
  const auto lr_beacon_before=count_text(light_log(),"light detect beacon try 1 success");
  set("sim/cockpit2/switches/beacon_on",0,1);wait(160);
  verify(count_text(light_log(),"light detect beacon try 1 success")==lr_beacon_before+1,"LR backend also executes light-triggered capture");

  const auto calibra_model=std::filesystem::u8path(argv[3])/"A330-200.acf";
  {std::ofstream f(calibra_model);f<<"I\n1200 Version\n\nP acf/_ICAO A332\n"
      <<"P acf/_author Laminar authors; A330-200: Calibra Simulations\nP acf/_studio Laminar Research\n"
      <<"P acf/_cgZ 89.284\nP _gear/0/_gear_z 21.860000610\n";}
  configure(argv[2],argv[3],calibra_model.u8string().c_str());icao("A332");message(0,106,nullptr);message(0,102,nullptr);wait(60);
  const auto calibra_report=report();
  verify(calibra_report.find("AIRCRAFT_BACKEND id=calibra manufacturer=\"Calibra Simulations\"")!=std::string::npos&&
         calibra_report.find("profile_match=1 aircraft_match=1")!=std::string::npos&&
         calibra_report.find("FMS source=LR_MCDU2")!=std::string::npos&&observers("sim/FMS")>0,
         "Calibra has its own identity and profile, with the LR MCDU2 source bound");
  const auto calibra_log=read(package/"diagnostics.log");
  verify(calibra_log.find("a332.json")!=std::string::npos&&calibra_log.find(
         "family=calibra ICAO=A332 nose_m=27.220835 tail_m=31.599165 half_span_m=30.150000 fallback_a320=0")!=std::string::npos,
         "Calibra loads its own display profile and calibrated A332 envelope");
  for(int side=0;side<2;++side) {
   const auto unit=std::to_string(side+1);
   const std::string suffix=side?"fo":"capt";
   set(("laminar/A333/nd"+unit+"/display_state").c_str(),0,3);
   set(("laminar/A333/knobs/EFIS_mode_pos_"+suffix).c_str(),0,3);
   set(("laminar/A333/ND/draw_map_mode_"+suffix).c_str(),0,2);
   for(const char* signal:{"att","hdg","lrn"})set(("laminar/A333/adiru"+unit+"/"+signal+"_status").c_str(),0,1);
  }
  set("sim/cockpit2/EFIS/map_range_nm",0,20);
  set("sim/cockpit2/EFIS/map_range_nm_copilot",0,20);
  set("sim/cockpit2/EFIS/map_range",0,1);
  set("sim/cockpit2/EFIS/map_range_copilot",0,1);
  set("laminar/A333/data/flight_phase",0,7);wait(5);
  set("laminar/A333/data/flight_phase",0,8);wait(5);
  const auto landing_report=report();
  verify(landing_report.find("ND_state side=0 enabled=1 blocked=\n")!=std::string::npos&&
         landing_report.find("ND_state side=1 enabled=1 blocked=\n")!=std::string::npos&&
         get("sim/cockpit2/EFIS/map_range",0)==0&&get("sim/cockpit2/EFIS/map_range_copilot",0)==0&&
         get("sim/cockpit2/EFIS/map_range_nm",0)==10&&get("sim/cockpit2/EFIS/map_range_nm_copilot",0)==10,
         "Calibra touchdown opens both OANS sides at physical 10 NM via its inherited FWS phase");
  configure(argv[2],argv[3],lr_model.u8string().c_str());icao("A333");message(0,106,nullptr);message(0,102,nullptr);wait(60);
  const auto restored_lr=report();
  verify(restored_lr.find("AIRCRAFT_BACKEND id=lr manufacturer=\"Laminar Research\"")!=std::string::npos&&
         restored_lr.find("profile_match=1 aircraft_match=1")!=std::string::npos&&
         restored_lr.find("ND_state side=0 enabled=0")!=std::string::npos,
         "Switching back reloads the stock A333 profile and resets Calibra overlay state");

  scenario("native/zibo-deferred-direct-source");
  const auto zibo_model=std::filesystem::u8path(argv[3])/"pruned-zibo.acf";
  {std::ofstream f(zibo_model);f<<"P acf/_studio Laminar Research modified by Zibo and Twkster\nP acf/_ICAO B738\nP acf/_cgZ 59.5\nP _gear/0/_gear_z 13.59\n";}
  menu_click(menu("mcdu2_full_close"));advance(.1f);
  auto text=function<void(*)(const char*,const char*)>(mock,"MockSetData");
  text("laminar/B738/fms/ref_icao","ZUUU");text("laminar/B738/fms/ref_runway","02L");
  text("laminar/B738/fms/dest_icao","ZSPD");text("laminar/B738/fms/dest_runway","01L");
  configure(argv[2],argv[3],zibo_model.u8string().c_str());icao("B738");message(0,106,nullptr);message(0,102,nullptr);wait(60);
  verify(report().find("FMS source=ZIBO_DATAREF enabled=1")!=std::string::npos&&observers("sim/FMS")==0&&observers("AirbusFBW/")==0,"Zibo source works with MCDU automation disabled and no prior listeners");
  const int before_writes=writes();cmd("laminar/B738/button/fmc2_exec");advance(2.9f);
  verify(report().find("observed=0 age=")!=std::string::npos,"source does not read before key cooldown");advance(.2f);
  verify(report().find("destination=ZSPD")!=std::string::npos&&writes()==before_writes,"deferred read publishes endpoints without writes");

  scenario("native/unsupported-disable-stop-cleanup");
  const auto unsupported=std::filesystem::u8path(argv[3])/"pruned-unsupported.acf";{std::ofstream f(unsupported);f<<"P acf/_studio Other Vendor\nP acf/_ICAO A20N\n";}
  configure(argv[2],argv[3],unsupported.u8string().c_str());icao("A20N");provider(0);message(0,106,nullptr);message(0,102,nullptr);wait(60);
  verify(report().find("AIRCRAFT_BACKEND id=NONE")!=std::string::npos&&report().find("FMS source=NONE")!=std::string::npos&&observers("laminar/B738/button/fmc")==0,"unsupported vendor drops stale source and key observers");
  cmd("toliss_oans/route_plan");
  const int route=visible_window("ToLiss OANS - Route Plan");
  verify(route>=0,"route planner opens before disable");
  click_at(route,35,160);verify(focus()==route,"route input focused before disable");
  disable();verify(focus()==-1,"disable releases keyboard focus");cmd("toliss_oans/capt_airport");verify(focus()==-1,"disabled command cannot reacquire focus");
  stop();stop=nullptr;verify(resources()==0,"stop unregisters windows, commands, observers, worker callbacks");
  FreeLibrary(plugin);plugin=nullptr;FreeLibrary(mock);mock=nullptr;return 0;
 }catch(const std::exception& e){std::cerr<<e.what()<<" WindowsError="<<GetLastError()<<'\n';if(stop)stop();if(plugin)FreeLibrary(plugin);if(mock)FreeLibrary(mock);return 1;}
}
