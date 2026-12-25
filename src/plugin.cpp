// ToLiss OANS native plugin. See LICENSE and THIRD_PARTY_NOTICES.md.
#include <XPLMPlugin.h>
#include <XPLMProcessing.h>
#include <XPLMDataAccess.h>
#include <XPLMDisplay.h>
#include <XPLMGraphics.h>
#include <XPLMMenus.h>
#include <XPLMPlanes.h>
#include <XPLMUtilities.h>
#ifdef _WIN32
#include <windows.h>
#include <winhttp.h>
#else
#include "mac_platform.hpp"
#include "mac_http.hpp"
#include <dlfcn.h>
#endif
#include "gl_platform.hpp"
#include "core.hpp"
#include "route_plan.hpp"
#include "aircraft_limits.hpp"
#include "route_clip.hpp"
#include "auto_taxi.hpp"
#include "btv_rollout.hpp"
#include "btv_taxi_handoff.hpp"
#include "taxi_capture.hpp"
#include "menu_layout.hpp"
#include "menu_language.hpp"
#include "about_panel.hpp"
#include "detail_log.hpp"
#include "nd_ui.hpp"
#include "aircraft_profile.hpp"
#include "aircraft/backend.hpp"
#include "aircraft/efis_zoom.hpp"
#include "aircraft/ff767/backend.hpp"
#include "aircraft/magknight/display.hpp"
#include "aircraft/magknight/range_control.hpp"
#include "gl_state.hpp"
#include "gl_coords.hpp"
#include "gl_font.hpp"
#include "a350_gl.hpp"
#include "map_texture.hpp"
#include "dsf_buildings.hpp"
#include "map_viewport.hpp"
#include "fms_source.hpp"
#include "plan_airport.hpp"
#include "runway_ahead.hpp"
#include <algorithm>
#include <cmath>
#include <condition_variable>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <fstream>
#include <iomanip>
#include <limits>
#include <memory>
#include <mutex>
#include <set>
#include <sstream>
#include <stdexcept>
#include <thread>

using namespace oans;
namespace {
constexpr const char* version="0.5.4";
constexpr float white[3]={1,1,1},cyan[3]={.20f,.90f,1},green[3]={0,1,0},amber[3]={1,.65f,0};
constexpr float taxi_yellow[3]={.95f,.83f,0},magenta[3]={1,.35f,1};
AtlasFont map_font;
bool map_text=false;
std::filesystem::path plugin_dir,sim_dir,aircraft_dir;
void log(const std::string& s) {
    OANS_TRACE("EVENT "+s);
    XPLMDebugString(("[ToLissOANS] "+s+"\n").c_str());
    if(!plugin_dir.empty()) {std::ofstream f(plugin_dir/"diagnostics.log",std::ios::app);f<<s<<'\n';}
}
#if OANS_DEBUG
// Display investigation is opt-in with the debug package.
void display_log(const std::string& s) {
    ::oans::detail::write("DISPLAY",s);
    log(s);
}
#else
#define display_log(message) ((void)0)
#endif
struct Ref {
    XPLMDataRef id=nullptr;int type=0,count=0;bool writable=false;
#if OANS_DEBUG
    std::string source;
#endif
    void bind(const char* name) {
        OANS_TRACE_SCOPE();OANS_TRACE(std::string("DataRef bind ")+name);
#if OANS_DEBUG
        source=name;
#endif
        id=XPLMFindDataRef(name);OANS_TRACE("XPLMFindDataRef returned; query type next");
        type=id?XPLMGetDataRefTypes(id):0;OANS_TRACE("XPLMGetDataRefTypes returned; query writable next");
        writable=id&&XPLMCanWriteDataRef(id);OANS_TRACE("XPLMCanWriteDataRef returned; query array count next");
        count=id?(type&xplmType_FloatArray?XPLMGetDatavf(id,nullptr,0,0):type&xplmType_IntArray?XPLMGetDatavi(id,nullptr,0,0):1):0;
        OANS_TRACE(std::string("DataRef bound ")+name+" found="+std::to_string(id!=nullptr)+" type="+std::to_string(type)+" count="+std::to_string(count)+" writable="+std::to_string(writable));
    }
    bool has(int i=0) const {return id&&i>=0&&i<count;}
    bool numeric(int i=0) const {return has(i)&&(type&(xplmType_Int|xplmType_Float|xplmType_Double|xplmType_IntArray|xplmType_FloatArray));}
    bool set_detent(int v) const {
        if(!id||!writable)return false;
        if(type&xplmType_Int)XPLMSetDatai(id,v);
        else if(type&xplmType_Float)XPLMSetDataf(id,static_cast<float>(v));
        else if(type&xplmType_Double)XPLMSetDatad(id,v);
        else return false;
        return true;
    }
    double get(int i=0,double fallback=0) const {
        OANS_TRACE_SCOPE();OANS_TRACE("DataRef read "+source+" index="+std::to_string(i)+" type="+std::to_string(type)+" count="+std::to_string(count));
        auto result=[&](double v){OANS_TRACE("DataRef result "+source+" index="+std::to_string(i)+" value="+std::to_string(v));return v;};
        if(!has(i))return result(fallback);
        if(type&xplmType_Double)return result(XPLMGetDatad(id));
        if(type&xplmType_Float)return result(XPLMGetDataf(id));
        if(type&xplmType_Int)return result(XPLMGetDatai(id));
        if(type&xplmType_FloatArray) {float v=0;return result(XPLMGetDatavf(id,&v,i,1)==1?v:fallback);}
        if(type&xplmType_IntArray) {int v=0;return result(XPLMGetDatavi(id,&v,i,1)==1?v:fallback);}
        return result(fallback);
    }
    // TCAS metadata is 64 fixed eight-byte records, not one C string.
    std::string traffic_text(size_t slot) const {
        if(!id||!(type&xplmType_Data)||slot>=64)return {};
        char bytes[8]={};int n=XPLMGetDatab(id,bytes,static_cast<int>(slot*8),8);
        std::string text;
        for(int i=0;i<std::min(n,7)&&bytes[i];++i) {
            unsigned char c=static_cast<unsigned char>(bytes[i]);
            if(c>=32&&c<=126)text+=static_cast<char>(std::toupper(c));
        }
        while(!text.empty()&&text.back()==' ')text.pop_back();
        const auto start=text.find_first_not_of(' ');
        return start==std::string::npos?std::string{}:text.substr(start);
    }
    bool array(std::vector<double>& out) const {
        OANS_TRACE_SCOPE();OANS_TRACE("DataRef array read "+source+" count="+std::to_string(count));
        out.clear();if(!id||count<=0)return false;
        if(type&xplmType_FloatArray) {
            std::vector<float> values(static_cast<size_t>(count));
            int n=XPLMGetDatavf(id,values.data(),0,count);if(n<=0)return false;
            out.assign(values.begin(),values.begin()+n);return true;
        }
        if(type&xplmType_IntArray) {
            std::vector<int> values(static_cast<size_t>(count));
            int n=XPLMGetDatavi(id,values.data(),0,count);if(n<=0)return false;
            out.assign(values.begin(),values.begin()+n);return true;
        }
        return false;
    }
};
std::map<std::string,Ref> refs;
const Ref& dr(const std::string& n) {
    static const Ref missing;auto it=refs.find(n);return it==refs.end()?missing:it->second;
}
double value(const std::string& n,int i=0,double fallback=0) {return dr(n).get(i,fallback);}
const aircraft::Bindings simulator_names={
    {"lat","sim/flightmodel/position/latitude"},{"lon","sim/flightmodel/position/longitude"},
    {"speed","sim/flightmodel/position/groundspeed"},{"psi","sim/flightmodel/position/psi"},
    {"track_true","sim/flightmodel/position/hpath"},
    {"tcas_id","sim/cockpit2/tcas/targets/modeS_id"},
    {"tcas_lat","sim/cockpit2/tcas/targets/position/lat"},
    {"tcas_lon","sim/cockpit2/tcas/targets/position/lon"},
    {"tcas_psi","sim/cockpit2/tcas/targets/position/psi"},
    {"tcas_speed","sim/cockpit2/tcas/targets/position/V_msc"},
    {"tcas_vx","sim/cockpit2/tcas/targets/position/vx"},
    {"tcas_vz","sim/cockpit2/tcas/targets/position/vz"},
    {"tcas_flight","sim/cockpit2/tcas/targets/flight_id"},
    {"tcas_type","sim/cockpit2/tcas/targets/icao_type"},
    {"tas","sim/flightmodel/position/true_airspeed"},{"magpsi","sim/flightmodel/position/mag_psi"},
    {"theta","sim/flightmodel/position/theta"},{"phi","sim/flightmodel/position/phi"},
    {"lx","sim/flightmodel/position/local_x"},{"ly","sim/flightmodel/position/local_y"},{"lz","sim/flightmodel/position/local_z"},
    {"ground","sim/flightmodel2/gear/on_ground"},{"paused","sim/time/paused"},
    {"bus","sim/cockpit2/electrical/bus_volts"},
    {"view","sim/graphics/view/view_type"},{"vr","sim/graphics/VR/enabled"},
    {"world","sim/graphics/view/world_matrix"},{"acf","sim/graphics/view/acf_matrix"},{"projection","sim/graphics/view/projection_matrix_3d"},
    {"hx","sim/graphics/view/pilots_head_x"},{"hy","sim/graphics/view/pilots_head_y"},{"hz","sim/graphics/view/pilots_head_z"},
    {"hpsi","sim/graphics/view/pilots_head_psi"},{"htheta","sim/graphics/view/pilots_head_the"},{"hphi","sim/graphics/view/pilots_head_phi"},
    {"ww","sim/graphics/view/window_width"},{"wh","sim/graphics/view/window_height"},
    {"rt","sim/graphics/view/panel_render_type"},{"pl","sim/graphics/view/panel_total_pnl_l"},
    {"fbo","sim/graphics/view/current_gl_fbo"},{"reverseY","sim/graphics/view/is_reverse_y"},
    {"pb","sim/graphics/view/panel_total_pnl_b"},{"pr","sim/graphics/view/panel_total_pnl_r"},{"pt","sim/graphics/view/panel_total_pnl_t"},
    {"icao","sim/aircraft/view/acf_ICAO"},
};
const char* cursor_settings[]={"pink_vertical","pink_horizontal","yellow_vertical","yellow_horizontal"};
const char* detail_quality_settings[]={"ultra","max","xhigh","high","medium","low"};
enum class ZoomMode {wheel,wheel_only,wheel_all};
constexpr int zoom_mode_actions[]={46,45,47};
constexpr const char* zoom_settings[]={"wheel","wheel_only","wheel_all"};
struct Config {bool nd=true,test=false,fms=false,simple_stand_names=true,status_bar=true,adsb_in=false,close_when_takeoff=false,with_light=false,zoom_buttons=false,native_zoom_wheel=false;MenuLanguage language=MenuLanguage::automatic;ZoomMode zoom_mode=ZoomMode::wheel;int cursor_style=0,detail_quality=4,route_speed_kt=30;};
std::string current_surface;
double surface_sample_at=0;
SurfaceTracker surface_tracker;
Config config;
double status_bar_height() {return config.status_bar&&!config.test?stus_bar_height:0;}
FmsPort fms_port;
const aircraft::Backend* aircraft_backend=nullptr;
char route_minimum_class=0;
bool ff767_nd() {return aircraft_backend&&std::strcmp(aircraft_backend->id,"ff767")==0;}
bool plan_airport_supported() {
    return ff767_nd()||(aircraft_backend&&uses_airbus_flight_phases(aircraft_backend->id));
}
const aircraft::DataAccess aircraft_data{value,[](const std::string& key,int i){return dr(key).numeric(i);}};
bool oans_arc[2]={false,false};
int nd_mode(int side) {
    if(side>=0&&side<2&&oans_arc[side])return 3; // OANS projection only; never move the aircraft selector.
    return aircraft_backend?aircraft_backend->nd_mode(aircraft_data,side):-1;
}

RunwayAhead runway_advisory;
struct AdvisoryTest {
    std::string airport_query,runway_query,requested_airport,requested_runways;
    std::string message="Enter airport and runway, then Enable test.";
    bool active=false,pending=false,steady=true,replace=true,focused=false;
    int field=0;
    std::shared_ptr<Airport> airport;
    std::vector<RunwayAheadHit> hits;
} advisory_test;
double advisory_choose_at=0;
constexpr double airport_query_interval=30; // Seconds between periodic airport selections.
double fms_bind_at=0;
unsigned fms_generation_seen=0;
efis_zoom::Profile zoom_profile;
bool enabled=false,profile_ok=false,aircraft_ok=false,manual_airport=false;
int nd_on[2]={0,0}; // 787: off / ND pane / full display; other aircraft: off / on
magknight::RangeControl mk_range_control;
bool mk_was_airborne=false;
bool three_stage_nd() {return aircraft_backend&&std::strcmp(aircraft_backend->id,"magknight")==0;}
bool efis_available() {return zoom_profile.installed()&&(!zoom_profile.a339||value("has_oans")<.5);}
bool native_range_knob() {return three_stage_nd()||efis_available();}
bool zoom_uses_buttons() {return native_range_knob()?!config.native_zoom_wheel:config.zoom_buttons;}
bool wheel_enters_oans() {return native_range_knob()?config.native_zoom_wheel:!config.zoom_buttons&&config.zoom_mode!=ZoomMode::wheel;}
bool wheel_controls_native_range() {return native_range_knob()?config.native_zoom_wheel:!config.zoom_buttons&&config.zoom_mode==ZoomMode::wheel_all;}
bool oans_switch_visible(int side) {
    if(native_range_knob()||wheel_enters_oans())return false;
    return nd_on[side]||!ff767_nd()||ff767::minimum_nd_range(aircraft_data,side);
}
bool boeing_nd() {return three_stage_nd()||ff767_nd();}
const double (*nd_corners(int side))[3] {
    return aircraft_backend&&aircraft_backend->nd_corners?
        aircraft_backend->nd_corners(aircraft_data,side):profile::current.nd_corners[side];
}
bool nd_half_right(int side) {const int i=side*4;return aircraft_data.value("mk_nav",i,0)!=1&&aircraft_data.value("mk_nav",i+1,0)==1;}
double nd_aspect(int id) {
    return id<2&&boeing_nd()?magknight::display::aspect(nd_corners(id),ff767_nd()?2:nd_on[id]):1;
}
Vec2 map_pointer(int id,Vec2 p) {p.x=magknight::display::map_x(p.x,nd_aspect(id));return p;}
std::array<double,4> nd_render_uv(int side) {
    const auto uv=aircraft_backend->uv(aircraft_data,side,false);
    return three_stage_nd()?magknight::display::uv(uv,nd_on[side],nd_half_right(side)):
        std::array<double,4>{uv[0],uv[1],uv[2],uv[3]};
}
bool aircraft_probe_complete=false,aircraft_report_pending=false;
bool airport_position_pending=true,first_oans_open=true;
bool airborne_open_pending=false,airborne_open_locked=false;
PlanAirportSelection plan_airport_selection;
bool last_plan_context=false;
double bind_at=0,model_check_at=0,choose_at=0,heartbeat=0,traffic_sample_at=0;
std::string status="INITIALIZING";
UiState views[3]; // captain, first officer, diagnostic popup
AirportDatabaseStatus airport_database_status;
Gesture gestures[3];
int input_owner=-1,captured_view=-1;
int cursor_view=-1,cursor_x=0,cursor_y=0;
double cursor_seen=-100;
std::optional<Vec2> pointer_on_map(int id);
bool search_built[3]={false,false,false};
int runway_index=-1;
XPLMWindowID window=nullptr,mouse_window=nullptr,test_window=nullptr,about_window=nullptr;
XPLMWindowID route_window=nullptr;
XPLMWindowID btv_window=nullptr;
struct BtvForm {
    std::array<std::string,3> fields;
    RouteMessage error;
    std::optional<BtvTarget> target;
    Runway runway;
    Geo airport_origin;
    BtvRollout rollout;
    std::shared_ptr<const Airport> airport_data;
    std::vector<Vec2> exit_track;
    size_t selected=0;
    bool focused=false,replace=false,loading=false,complete=false;
    bool auto_taxi_armed=false,waiting_for_position=false;
} btv_form;
struct BtvRefs {
    Ref brake_override,left_brake,right_brake,external_override,manual_left,manual_right;
    Ref parking,replay,time_scale,heading,lever,reverse,spoilers,spoilers_deployed,friction,total_left,total_right;
    Ref pilot_axes,pilot_axes_available;
    std::array<Ref,3> autobrakes;
    double brake_response_wait=0;
    bool owned=false;
} btv_refs;
struct BtvTaxiHandoff {
    static constexpr double window=10,stable_required=2,lever_limit=.35;
    std::shared_ptr<const Airport> airport;
    std::vector<Vec2> track;
    Runway runway;
    BtvRefs sensors;
    double elapsed=0;
    std::optional<double> ready_since={};
    bool controls_bound=false,command_input=false;
};
std::optional<BtvTaxiHandoff> btv_handoff;
RoutePlan route_plan;
AutoTaxi auto_taxi;
struct TaxiRefs {
    Ref steer_override,brake_override,throttle_override,steer,steer_actual,left_brake,right_brake,throttle;
    std::array<Ref,3> zibo_sim_overrides;
    Ref steerable,gear_z,steering_limit,engines,running,n1,lever,parking,parking_valve,replay,time_scale,yaw_rate;
    Ref pilot_axes,pilot_axes_available;
    std::array<Ref,2> pilot_tiller;
    TaxiN1Governor n1_governor;
    RouteMessage n1_fault;
    std::shared_ptr<const Airport> airport_data;
    int gear=-1,engine_count=0;
    double wheelbase=0,max_steering=0;
    double parking_release_time=0;
    bool owned=false,toliss=false,zibo=false,magknight=false,magknight_brakes_written=false,waiting_for_idle=false;
    bool aircraft_owns_override(const Ref& ref) const {
        return magknight&&(&ref==&steer_override||&ref==&throttle_override);
    }
} taxi_refs;
std::vector<std::pair<XPLMCommandRef,void*>> taxi_brake_commands;
RouteMessage taxi_message;
std::vector<std::array<Vec2,4>> route_quads;
std::string route_query;
std::string route_speed_edit;
bool speed_focused=false,speed_replace=false;
RouteMessage route_message;
bool route_focused=false,route_dragging=false;
size_t route_caret=0,route_anchor=0,route_first=0;
std::string route_window_title;
std::string route_pending_icao,route_pending_query;
XPLMMenuID menu=nullptr;int menu_item=-1;
struct MenuBinding {XPLMMenuID menu=nullptr;int index=-1;};
std::array<MenuBinding,48> menu_bindings{};
bool native_zoom_menu=false;
std::vector<MenuBinding> menu_label_bindings;
std::vector<XPLMMenuID> submenus;
void check_menu_action(int action,bool checked) {
    const auto& binding=menu_bindings.at(action);
    if(binding.menu&&binding.index>=0)
        XPLMCheckMenuItem(binding.menu,binding.index,checked?xplm_Menu_Checked:xplm_Menu_Unchecked);
}

bool chinese_menu() {
    return menu_uses_chinese(config.language,XPLMGetLanguage()==xplm_Language_Chinese);
}
const char* settings_label(std::string_view id,const char* english,bool chinese) {
    if(native_zoom_menu&&id=="zoom_buttons")return chinese?"仅旋钮":"Knob Only";
    return localized_menu_label(id,english,chinese);
}
void update_route_title();
void update_language_menu() {
    const bool chinese=chinese_menu();
    for(size_t i=0;i<menu_label_bindings.size();++i) {
        const auto& entry=menu_layout[i];const auto& binding=menu_label_bindings[i];
        if(binding.menu&&binding.index>=0)
            XPLMSetMenuItemName(binding.menu,binding.index,settings_label(entry.id,entry.label,chinese),0);
    }
    check_menu_action(40,config.language==MenuLanguage::english);
    check_menu_action(41,config.language==MenuLanguage::chinese);
    update_route_title();
}

void update_cursor_menu() {
    for(int i=0;i<4;++i)check_menu_action(24+i,config.cursor_style==i);
}
void update_zoom_menu() {
    if(native_zoom_menu) {
        check_menu_action(42,!config.native_zoom_wheel);
        check_menu_action(44,config.native_zoom_wheel);
        return;
    }
    check_menu_action(42,config.zoom_buttons);
    check_menu_action(44,!config.zoom_buttons);
    for(int i=0;i<3;++i) {
        const int action=zoom_mode_actions[i];
        const auto& binding=menu_bindings[action];
        if(binding.menu&&binding.index>=0)
            XPLMEnableMenuItem(binding.menu,binding.index,!config.zoom_buttons);
        check_menu_action(action,static_cast<int>(config.zoom_mode)==i);
    }
}

bool draw_registered=false,loop_registered=false;
bool ff767_draw_registered=false;
double render_gain=1,render_aspect=1;
std::vector<std::pair<XPLMCommandRef,int>> commands;
std::shared_ptr<Airport> airport;
std::vector<A350Traffic> traffic_targets;
bool aircraft_position_ready(int side=-1);
void refresh_tcas_targets() {
    OANS_TRACE_SCOPE();
    if(!config.adsb_in) {traffic_targets.clear();return;}
    std::vector<double> ids,lats,lons,psis,speeds,vxs,vzs;
    if(!dr("tcas_id").array(ids)||!dr("tcas_lat").array(lats)||!dr("tcas_lon").array(lons)||
       !dr("tcas_psi").array(psis)||!dr("tcas_speed").array(speeds)) {traffic_targets.clear();return;}
    dr("tcas_vx").array(vxs);dr("tcas_vz").array(vzs);
    const size_t count=std::min({ids.size(),lats.size(),lons.size(),psis.size(),speeds.size()});
    std::vector<TcasTrafficSample> samples;samples.reserve(count);
    for(size_t i=0;i<count;++i)samples.push_back({static_cast<int>(i),static_cast<int>(ids[i]),
        lats[i],lons[i],psis[i],speeds[i],dr("tcas_flight").traffic_text(i),dr("tcas_type").traffic_text(i),
        i<vxs.size()&&i<vzs.size()?std::hypot(vxs[i],vzs[i]):-1});
    traffic_targets=filter_tcas_traffic(samples,value("lat"),value("lon"));
}
std::vector<MapFeature> map_features[4];
void update_stand_names() {
    check_menu_action(20,config.simple_stand_names);
    check_menu_action(21,!config.simple_stand_names);
    map_features[2].clear();
    if(airport)for(const auto& s:airport->stands)map_features[2].push_back({stand_name(s.name,config.simple_stand_names),s.pos});
    std::sort(map_features[2].begin(),map_features[2].end(),[](const auto& a,const auto& b){return a.name<b.name;});
    for(auto& view:views)if(view.feature_kind==2) {
        view.feature_selection=-1;view.feature_first=0;view.feature_initial='-';
        view.feature_dropdown=view.feature_initial_dropdown=false;
    }
}
std::optional<Homography> click_inverse[2],efis_inverse[2][2];
std::array<Vec2,4> click_quad[2];
double click_update_at=-1;
double click_camera_gap=-1,click_window_size[2]={},click_screen_bounds[4]={};
std::array<double,16> click_world_used{},click_acf_used{},click_projection_used{};
int pass_count[3]={0,0,0},hit_count[2]={0,0};
struct PanelTrace {
    double time=-1,bounds[4]={},target[4]={};
    double sampled_at=-1;
    std::uint64_t sample_generation=0;
    GLint viewport[4]={},polygon[2]={},blend_equation=0,scissor[4]={},program=0,vao=0,vbo=0;
    double projected[2][4]={};
    bool cull=false,logic=false,stencil=false,scissor_on=false;
    unsigned submitted[2]={0,0};
    std::string blocked[2];
};
PanelTrace panel_trace[3];
std::uint64_t panel_trace_generation=1;
bool panel_probe_requested=false;
const char* nd_blocked(int side);
const char* nd_overlay_blocked(int side,bool ignore_range=false);
bool advisory_display_available(int side,bool pfd);
std::string selected_runway(const Airport* source,int view);
const Airport* displayed_advisory_airport();
std::vector<RunwayAheadHit> displayed_advisories() {
    if(advisory_test.pending)return {};
    const auto& hits=advisory_test.active?advisory_test.hits:runway_advisory.hits();
    return orient_runway_advisories(displayed_advisory_airport(),hits,
        dr("psi").numeric()?value("psi"):std::numeric_limits<double>::quiet_NaN());
}
bool advisory_blink();

// Background workers handle scenery parsing and OSM cache I/O; XPLM and OpenGL stay on the sim thread.
std::thread worker;
std::thread building_worker;
std::mutex db_mutex;
std::condition_variable db_cv;
std::condition_variable building_cv;
std::atomic<bool> stop_worker{false},index_published{false};
std::atomic<bool> airport_map_loading{true};
AirportProximityIndex pending_airport_index; // Transferred once under db_mutex.
// The active indexes and runway filter belong to the simulator thread.
bool index_ready=false;
AirportProximityIndex filtered_airport_index,unfiltered_airport_index;
double airport_minimum_runway=0;
double airport_minimum_width=0;
const AirportProximityIndex& active_airport_index() {
    return airport_minimum_runway==0&&airport_minimum_width==0?unfiltered_airport_index:filtered_airport_index;
}
std::optional<IndexEntry> request;
std::optional<IndexEntry> advisory_request;
unsigned btv_request_id=0;
std::optional<std::pair<unsigned,IndexEntry>> btv_airport_request;
std::optional<std::pair<unsigned,std::shared_ptr<Airport>>> pending_btv_airport;
std::shared_ptr<Airport> advisory_airport,pending_advisory;
std::string advisory_requested;
std::shared_ptr<Airport> pending_airport;
std::shared_ptr<A350Map> a350_map,pending_map;
std::array<MapTexture,3> map_textures;
std::array<MapTexture,3> map_label_textures;
std::array<std::weak_ptr<A350Map>,3> texture_maps;
std::string pending_map_note,pending_map_icao;
bool pending_map_is_building_refresh=false;
std::deque<IndexEntry> building_queue;
std::set<std::string> building_pending;
std::unique_ptr<A350Map> a350_ui;
Box oans_box;
double oans_aircraft_y_shift(int id) {
    return id<2&&three_stage_nd()?35-magknight::display::standard_y_offset:0;
}
Box oans_hit_box(int id) {
    if(id<2&&three_stage_nd()) {
        const double width=20/nd_aspect(id),margin=6/nd_aspect(id),bottom=status_bar_height()+6;
        return nd_half_right(id)?Box{600-margin-width,bottom,600-margin,bottom+20}:
            Box{margin,bottom,margin+width,bottom+20};
    }
    auto box=oans_box;box.l=box.r-(box.r-box.l)/nd_aspect(id);
    const double shift=oans_aircraft_y_shift(id);box.b+=shift;box.t+=shift;
    return box;
}
Box oans_base_box;
int oans_vertical_offset=0;
int oans_horizontal_offset=0;
std::string oans_horizontal_query="0";
std::string oans_offset_query="0";
bool oans_slider_drag=false;
constexpr int oans_slider_limit=50;
void set_oans_vertical_offset(int pixels,bool update_field=true) {
    oans_vertical_offset=std::clamp(pixels,-600,600);
    oans_box=oans_base_box;
    oans_box.l+=oans_horizontal_offset;oans_box.r+=oans_horizontal_offset;
    oans_box.b-=oans_vertical_offset;oans_box.t-=oans_vertical_offset;
    if(update_field)oans_offset_query=std::to_string(oans_vertical_offset);
}
void set_oans_horizontal_offset(int pixels,bool update_field=true) {
    oans_horizontal_offset=std::clamp(pixels,-600,600);
    set_oans_vertical_offset(oans_vertical_offset,false);
    if(update_field)oans_horizontal_query=std::to_string(oans_horizontal_offset);
}
void apply_oans_offset_field(bool commit=false) {
    auto& query=advisory_test.field==3?oans_horizontal_query:oans_offset_query;
    try {
        size_t used=0;const int pixels=std::stoi(query,&used);
        if(used==query.size()) {
            if(advisory_test.field==3)set_oans_horizontal_offset(pixels,commit);
            else set_oans_vertical_offset(pixels,commit);
        }
    } catch(const std::exception&) {}
    if(commit)query=std::to_string(advisory_test.field==3?oans_horizontal_offset:oans_vertical_offset);
}
std::string worker_error,last_requested;
bool simulator_position_valid() {
    return dr("lat").numeric()&&dr("lon").numeric()&&
        std::isfinite(value("lat"))&&std::abs(value("lat"))<=90&&
        std::isfinite(value("lon"))&&std::abs(value("lon"))<=180;
}
bool aircraft_position_ready(int side) {
    // Simulator coordinates can exist before the aircraft has an IRS position.
    // MAP AVAIL can already be true while IRS alignment is still counting down.
    // Missing/invalid alignment status must not reveal simulator-truth positions.
    return aircraft_ok&&simulator_position_valid()&&
        aircraft_backend->position_ready(aircraft_data,side);
}
bool taxi_position_ready() {
    return aircraft_probe_complete&&(profile_ok?aircraft_position_ready():simulator_position_valid());
}
const Airport* displayed_advisory_airport() {return advisory_test.active?advisory_test.airport.get():advisory_airport.get();}
bool advisory_blink() {
    if(advisory_test.active)return advisory_test.steady||static_cast<int>(std::floor(heartbeat*2))%2==0;
    return runway_advisory.blink();
}

bool has_building_geometry(const A350Map& map) {
    const auto stats=map.stats();
    return stats.terminals>0||stats.buildings>0;
}

#ifdef _WIN32
struct WinHttpHandle {
    HINTERNET value=nullptr;
    ~WinHttpHandle(){if(value)WinHttpCloseHandle(value);}
};

std::string winhttp_error(const char* operation) {
    return std::string(operation)+" failed (WinHTTP "+std::to_string(GetLastError())+")";
}

#endif

std::string form_encode(const std::string& input) {
    static constexpr char hex[]="0123456789ABCDEF";
    std::string output;output.reserve(input.size()*3);
    for(unsigned char c:input) {
        if((c>='A'&&c<='Z')||(c>='a'&&c<='z')||(c>='0'&&c<='9')||c=='-'||c=='_'||c=='.'||c=='~')output.push_back(static_cast<char>(c));
        else if(c==' ')output.push_back('+');
        else {output.push_back('%');output.push_back(hex[c>>4]);output.push_back(hex[c&15]);}
    }
    return output;
}

#ifdef _WIN32
std::string post_overpass(const char* host,const std::string& body) {
    const std::wstring wide_host(host,host+std::strlen(host));
    WinHttpHandle session{WinHttpOpen(L"ToLissOANS/0.5.4 airport-map",WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                                      WINHTTP_NO_PROXY_NAME,WINHTTP_NO_PROXY_BYPASS,0)};
    if(!session.value)throw std::runtime_error(winhttp_error("WinHttpOpen"));
    if(!WinHttpSetTimeouts(session.value,10000,10000,20000,45000))
        throw std::runtime_error(winhttp_error("WinHttpSetTimeouts"));
    WinHttpHandle connection{WinHttpConnect(session.value,wide_host.c_str(),INTERNET_DEFAULT_HTTPS_PORT,0)};
    if(!connection.value)throw std::runtime_error(winhttp_error("WinHttpConnect"));
    WinHttpHandle request_handle{WinHttpOpenRequest(connection.value,L"POST",L"/api/interpreter",nullptr,
                                                    WINHTTP_NO_REFERER,WINHTTP_DEFAULT_ACCEPT_TYPES,WINHTTP_FLAG_SECURE)};
    if(!request_handle.value)throw std::runtime_error(winhttp_error("WinHttpOpenRequest"));
    constexpr wchar_t headers[]=L"Content-Type: application/x-www-form-urlencoded\r\n";
    if(!WinHttpSendRequest(request_handle.value,headers,static_cast<DWORD>(-1),
                           const_cast<char*>(body.data()),static_cast<DWORD>(body.size()),
                           static_cast<DWORD>(body.size()),0))
        throw std::runtime_error(winhttp_error("WinHttpSendRequest"));
    if(!WinHttpReceiveResponse(request_handle.value,nullptr))
        throw std::runtime_error(winhttp_error("WinHttpReceiveResponse"));
    DWORD status_code=0,status_size=sizeof(status_code);
    if(!WinHttpQueryHeaders(request_handle.value,WINHTTP_QUERY_STATUS_CODE|WINHTTP_QUERY_FLAG_NUMBER,
                            WINHTTP_HEADER_NAME_BY_INDEX,&status_code,&status_size,WINHTTP_NO_HEADER_INDEX))
        throw std::runtime_error(winhttp_error("WinHttpQueryHeaders"));
    if(status_code<200||status_code>=300)throw std::runtime_error("Overpass HTTP status "+std::to_string(status_code));
    std::string response;constexpr size_t max_response=32u*1024u*1024u;
    for(;;) {
        DWORD available=0;
        if(!WinHttpQueryDataAvailable(request_handle.value,&available))
            throw std::runtime_error(winhttp_error("WinHttpQueryDataAvailable"));
        if(!available)break;
        if(response.size()+available>max_response)throw std::runtime_error("Overpass response exceeds 32 MiB");
        const size_t offset=response.size();response.resize(offset+available);
        DWORD received=0;
        if(!WinHttpReadData(request_handle.value,response.data()+offset,available,&received))
            throw std::runtime_error(winhttp_error("WinHttpReadData"));
        response.resize(offset+received);
        if(!received)break;
    }
    return response;
}

#else
std::string post_overpass(const char* host,const std::string& body) {return mac_post_overpass(host,body);}
#endif

bool has_nonempty_osm_elements(const std::string& json) {
    const auto key=json.find("\"elements\"");if(key==std::string::npos)return false;
    auto at=json.find(':',key+9);if(at==std::string::npos)return false;
    ++at;while(at<json.size()&&std::isspace(static_cast<unsigned char>(json[at])))++at;
    if(at>=json.size()||json[at++]!='[')return false;
    while(at<json.size()&&std::isspace(static_cast<unsigned char>(json[at])))++at;
    return at<json.size()&&json[at]!=']';
}

std::shared_ptr<A350Map> download_osm_map(const IndexEntry& entry,const std::filesystem::path& assets,
                                          const std::filesystem::path& cache_file,const std::atomic<bool>& cancel,
                                          std::string& warning,const std::vector<RampParkingStripe>& ramp_stripes) {
    OANS_TRACE_SCOPE();
    std::string icao=entry.icao;
    std::transform(icao.begin(),icao.end(),icao.begin(),[](unsigned char c){return static_cast<char>(std::toupper(c));});
    if(icao.size()<3||icao.size()>8||!std::all_of(icao.begin(),icao.end(),[](unsigned char c){return (c>='A'&&c<='Z')||(c>='0'&&c<='9');})) {
        warning="invalid airport code for OSM query";return {};
    }
    const std::string query="[out:json][timeout:120];area[\"aeroway\"=\"aerodrome\"][\"icao\"=\""+icao+"\"]->.a;"
        "(way[\"building\"](area.a);way[\"aeroway\"=\"terminal\"](area.a);)->.w;"
        "(rel[\"building\"](area.a);rel[\"aeroway\"=\"terminal\"](area.a);)->.r;"
        ".w out tags geom;.r out body geom;";
    const std::string body="data="+form_encode(query);
    auto temporary=cache_file;temporary+=".download";
    std::error_code ignored;
    std::filesystem::create_directories(cache_file.parent_path(),ignored);
    if(ignored) {warning="cannot create OSM cache directory: "+ignored.message();return {};}
    std::string errors;
    constexpr std::array<const char*,2> endpoints={"overpass-api.de","overpass.private.coffee"};
    for(const char* host:endpoints) {
        if(cancel.load())return {};
        try {
            const auto response=post_overpass(host,body);
            if(!has_nonempty_osm_elements(response))throw std::runtime_error("Overpass returned no building elements");
            {
                std::ofstream file(temporary,std::ios::binary|std::ios::trunc);
                if(!file)throw std::runtime_error("cannot create temporary OSM cache");
                file.write(response.data(),static_cast<std::streamsize>(response.size()));
                if(!file)throw std::runtime_error("cannot write temporary OSM cache");
            }
            auto map=std::make_shared<A350Map>(assets,entry,temporary,&cancel,ramp_stripes);
            if(cancel.load()) {std::filesystem::remove(temporary,ignored);return {};}
#ifdef _WIN32
            if(!MoveFileExW(temporary.c_str(),cache_file.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH))
                throw std::runtime_error("cannot commit OSM cache (Windows "+std::to_string(GetLastError())+")");
#else
            std::filesystem::rename(temporary,cache_file);
#endif
            return map;
        } catch(const std::exception& e) {
            std::filesystem::remove(temporary,ignored);
            if(!errors.empty())errors+="; ";
            errors+=e.what();
        }
    }
    warning="OSM fallback failed: "+errors;return {};
}

struct MapLoadResult {
    std::shared_ptr<A350Map> map;
    std::string note;
    bool download_osm=false;
    std::vector<RampParkingStripe> ramp_stripes;
};

MapLoadResult load_airport_map(const IndexEntry& entry,const std::filesystem::path& plugin_root,
                               const std::atomic<bool>& cancel) {
    OANS_TRACE_SCOPE();
    const auto assets=plugin_root/"assets";
    const auto dsf_file=plugin_root/"cache"/("dsf_buildings_"+entry.icao+".json");
    const auto osm_file=plugin_root/"cache"/("osm2_"+entry.icao+".json");
    std::shared_ptr<A350Map> dsf_map;
    std::string dsf_reason;
    std::vector<RampParkingStripe> ramp_stripes;
    bool scanned_stripes=false;
    auto read_stripes=[&] {
        if(scanned_stripes||cancel.load())return;
        scanned_stripes=true;
        try {ramp_stripes=read_ramp_parking_stripes(sim_dir,entry,cancel);}
        catch(const std::exception& e) {OANS_TRACE("Ramp parking stripes: "+std::string(e.what()));}
    };
    auto is_regular_file=[](const std::filesystem::path& path) {
        std::error_code error;return std::filesystem::is_regular_file(path,error);
    };
    if(cancel.load())return {};
    if(is_regular_file(dsf_file)) {
        read_stripes();
        try {
            auto map=std::make_shared<A350Map>(assets,entry,dsf_file,&cancel,ramp_stripes);
            if(cancel.load())return {};
            if(has_building_geometry(*map))return {std::move(map),"Building source: reused DSF cache for "+entry.icao,false};
        } catch(const std::exception&) {
            // Missing, unreadable, corrupt or empty caches are rebuilt from scenery.
        }
    }
    try {
        OANS_TRACE("DSF extraction begin airport="+entry.icao);
        auto extracted=extract_runtime_dsf(sim_dir,entry,plugin_root/"cache",cancel);
        ramp_stripes=std::move(extracted.ramp_stripes);
        scanned_stripes=true;
        dsf_reason=extracted.note;
        if(!extracted.cache.empty()&&!cancel.load()) {
            dsf_map=std::make_shared<A350Map>(assets,entry,extracted.cache,&cancel,ramp_stripes);
            if(has_building_geometry(*dsf_map))return {std::move(dsf_map),extracted.note,false};
            dsf_reason="runtime DSF footprints could not produce map geometry";
        }
    } catch(const std::exception& e) {dsf_reason=std::string("runtime DSF extraction failed: ")+e.what();}
    read_stripes();
    if(cancel.load())return {};
    if(is_regular_file(osm_file)) {
        try {
            auto map=std::make_shared<A350Map>(assets,entry,osm_file,&cancel,ramp_stripes);
            if(has_building_geometry(*map))return {std::move(map),"Building fallback: reused cached OSM data ("+dsf_reason+")",false};
        } catch(const std::exception&) {
            // A damaged cache should not block a fresh request; the old file is replaced only after validation.
        }
    }
    if(cancel.load())return {};
    if(!dsf_map)dsf_map=std::make_shared<A350Map>(assets,entry,std::filesystem::path{},&cancel,ramp_stripes);
    return {std::move(dsf_map),"Building fallback: OSM download queued in background ("+dsf_reason+")",
        true,std::move(ramp_stripes)};
}

#ifdef FALCON_G3000
std::optional<IndexEntry> facade_job;
#ifdef FALCON_EASY
std::optional<std::pair<std::string,EasyScene>> facade_result;
#else
std::optional<std::pair<std::string,std::vector<TaxiFacade>>> facade_result;
#endif
#endif
void building_worker_main() {
    OANS_TRACE_SCOPE();
    while(!stop_worker) {
        std::optional<IndexEntry> job;
        {
            std::unique_lock<std::mutex> lock(db_mutex);
#ifdef FALCON_G3000
            building_cv.wait(lock,[]{return stop_worker||facade_job||!building_queue.empty();});
            if(stop_worker)return;
            if(facade_job){
                auto entry=std::move(*facade_job);facade_job.reset();lock.unlock();
                try {
#ifdef FALCON_EASY
                    auto data=read_easy_scene(sim_dir,entry,stop_worker);
#else
                    auto data=read_taxi_facades(sim_dir,entry,stop_worker);
#endif
                    lock.lock();
                    if(!stop_worker&&entry.icao==advisory_requested)
                        facade_result.emplace(entry.icao,std::move(data));
                }catch(const std::exception& e){OANS_TRACE(e.what());}
                continue;
            }
#else
            building_cv.wait(lock,[]{return stop_worker||!building_queue.empty();});
#endif
            if(stop_worker)return;
            job=std::move(building_queue.front());building_queue.pop_front();
        }
        std::string warning;
        std::shared_ptr<A350Map> map;
        std::string note;
        auto publish=[&] {
            if(map&&last_requested==job->icao&&(!pending_airport||pending_airport->icao==job->icao)) {
                pending_map=std::move(map);pending_map_icao=job->icao;pending_map_is_building_refresh=true;
                pending_map_note=note;
                if(!warning.empty())pending_map_note+="; "+warning;
            } else if(!warning.empty()&&last_requested==job->icao) {
                pending_map_note="Building fallback failed for "+job->icao+": "+warning;pending_map_icao=job->icao;
            }
        };
        try {
            OANS_TRACE("Building job "+job->icao);
            auto loaded=load_airport_map(*job,plugin_dir,stop_worker);
            map=std::move(loaded.map);note=std::move(loaded.note);
            if(loaded.download_osm&&!stop_worker) {
                if(!loaded.ramp_stripes.empty()) {
                    // Local paint is ready even if the building download is slow.
                    std::lock_guard<std::mutex> lock(db_mutex);
                    if(!stop_worker)publish();
                }
                auto downloaded=download_osm_map(*job,plugin_dir/"assets",
                    plugin_dir/"cache"/("osm2_"+job->icao+".json"),stop_worker,warning,loaded.ramp_stripes);
                if(downloaded) {map=std::move(downloaded);note="Building fallback: downloaded and cached OSM data for "+job->icao+"; "+note;}
            }
        } catch(const std::exception& e) {warning=e.what();}
        std::lock_guard<std::mutex> lock(db_mutex);
        building_pending.erase(job->icao);
        if(stop_worker)continue;
        publish();
    }
}

void worker_main() {
    OANS_TRACE_SCOPE();
    try {
        AirportProximityIndex canonical;
        {
            std::vector<IndexEntry> result;
            for(const auto& file:scenery_files(sim_dir)) {
                if(stop_worker)return;
                OANS_TRACE("Index scanning "+file.u8string());
                auto entries=scan_index(file,&stop_worker);result.insert(result.end(),entries.begin(),entries.end());
            }
            canonical=AirportProximityIndex(canonical_index(result));
        }
        {std::lock_guard<std::mutex> lock(db_mutex);pending_airport_index=std::move(canonical);}
        index_published=true;
        while(!stop_worker) {
            std::optional<IndexEntry> job;bool advisory_job=false;
            std::optional<unsigned> btv_job;
            {std::unique_lock<std::mutex> lock(db_mutex);db_cv.wait(lock,[]{return stop_worker||request||advisory_request||btv_airport_request;});
                if(stop_worker)return;
                // Ownship advisory data takes priority over optional map geometry.
                if(advisory_request) {job=std::move(advisory_request);advisory_request.reset();advisory_job=true;}
                else if(btv_airport_request) {
                    btv_job=btv_airport_request->first;
                    job=std::move(btv_airport_request->second);btv_airport_request.reset();
                }
                else {job=std::move(request);request.reset();}}
            try {
                OANS_TRACE("Worker airport="+job->icao+" file="+job->file.u8string()+" offset="+std::to_string(job->offset));
                auto loaded=std::make_shared<Airport>(load_airport(*job));
                if(advisory_job) {std::lock_guard<std::mutex> lock(db_mutex);pending_advisory=std::move(loaded);continue;}
                if(btv_job) {std::lock_guard<std::mutex> lock(db_mutex);pending_btv_airport.emplace(*btv_job,std::move(loaded));continue;}
                // Publish airport/runway geometry immediately. Scenery decoding and
                // network fallback use the separate building worker, so advisory
                // requests never wait behind DSF IO/decompression.
                MapLoadResult map_result{std::make_shared<A350Map>(plugin_dir/"assets",*job,std::filesystem::path{},&stop_worker),
                    "Buildings: checking DSF cache and local scenery in background",true};
                if(!map_result.map)continue;
                std::lock_guard<std::mutex> lock(db_mutex);
                if(last_requested!=job->icao)continue;
                pending_airport=std::move(loaded);
                if(!(pending_map_is_building_refresh&&pending_map_icao==job->icao)) {
                    pending_map=std::move(map_result.map);pending_map_note=std::move(map_result.note);
                    pending_map_icao=job->icao;pending_map_is_building_refresh=false;
                }
                if(map_result.download_osm&&!stop_worker&&last_requested==job->icao&&
                   building_pending.insert(job->icao).second) {
                    building_queue.push_back(*job);building_cv.notify_one();
                }
            }
            catch(const std::exception& e) {std::lock_guard<std::mutex> lock(db_mutex);
                if(btv_job) {pending_btv_airport.emplace(*btv_job,nullptr);continue;}
                if(advisory_job?advisory_requested==job->icao:last_requested==job->icao) {
                    worker_error=e.what();if(!advisory_job)airport_map_loading=false;
                }}
        }
    } catch(const std::exception& e) {std::lock_guard<std::mutex> lock(db_mutex);worker_error=e.what();airport_map_loading=false;index_published=true;}
}
void collect_airport_index() {
    if(index_ready||!index_published)return;
    {
        std::lock_guard<std::mutex> lock(db_mutex);
        if(!pending_airport_index.entries().empty())unfiltered_airport_index=std::move(pending_airport_index);
    }
    if(airport_minimum_runway!=0||airport_minimum_width!=0)
        filtered_airport_index=AirportProximityIndex(filter_airport_index(unfiltered_airport_index.entries(),
            airport_minimum_runway,airport_minimum_width));
    index_ready=true;
}
void start_worker() {
    OANS_TRACE_SCOPE();
    stop_worker=false;
    {std::lock_guard<std::mutex> lock(db_mutex);building_queue.clear();building_pending.clear();pending_map_is_building_refresh=false;}
    building_worker=std::thread(building_worker_main);worker=std::thread(worker_main);
}
void finish_worker() {
    OANS_TRACE_SCOPE();
    stop_worker=true;db_cv.notify_all();building_cv.notify_all();
    if(worker.joinable())worker.join();
    if(building_worker.joinable())building_worker.join();
}
void request_airport(const IndexEntry& e) {
    OANS_TRACE_SCOPE();
    std::lock_guard<std::mutex> lock(db_mutex);airport_map_loading=true;request=e;last_requested=e.icao;db_cv.notify_one();
}
bool save_config_setting(const std::string& setting,const std::string& lines) {
    const bool change_zoom=setting=="zoom_mode";
    std::ifstream in(plugin_dir/"config.ini");std::string line,contents;
    std::error_code error;
    if(!in&&(std::filesystem::exists(plugin_dir/"config.ini",error)||error))return false;
    while(std::getline(in,line)) {
        auto key=line.substr(0,line.find('='));
        key.erase(std::remove_if(key.begin(),key.end(),[](unsigned char c){return std::isspace(c);}),key.end());
        if(key!=setting&&!(change_zoom&&(key=="scale_button"||key=="zoom_input")))contents+=line+"\n";
    }
    if(in.bad())return false;
    in.close();
    const auto temp=plugin_dir/"config.ini.tmp";
    std::ofstream out(temp);
    if(!out)return false;
    out<<contents;
    out<<lines;
    out.close();
    if(out) {
        std::filesystem::rename(temp,plugin_dir/"config.ini",error);
        if(!error)return true;
    }
    std::filesystem::remove(temp,error);
    return false;
}

void read_config() {
    OANS_TRACE_SCOPE();
    config={};std::ifstream in(plugin_dir/"config.ini");std::string line;
    OANS_CONFIG("config.ini path="+(plugin_dir/"config.ini").u8string()+(in?" found; reading":" missing/unreadable; using defaults"));
    std::optional<bool> zoom_buttons;
    std::optional<bool> legacy_zoom_buttons;
    std::optional<ZoomMode> zoom_mode;
    while(std::getline(in,line)) {
        const auto p=line.find('=');if(p==std::string::npos)continue;
        std::string key=line.substr(0,p),v=line.substr(p+1);
        key.erase(std::remove_if(key.begin(),key.end(),[](unsigned char c){return std::isspace(c);}),key.end());
        bool yes=std::atoi(v.c_str())==1;
        if(key=="native_zoom_wheel")config.native_zoom_wheel=yes;
        if(key=="route_speed_kt") {
            std::istringstream input(v);
            int speed;
            char extra;
            if((input>>speed)&&!(input>>extra)&&speed>=5&&speed<=30)config.route_speed_kt=speed;
        }
        if(key=="stand_name")config.simple_stand_names=v.find("complex")==std::string::npos;
        if(key=="stus_bar")config.status_bar=yes;
        if(key=="scale_button") {
            config.zoom_buttons=yes;
            config.zoom_mode=yes?ZoomMode::wheel:ZoomMode::wheel_only;
        }
        if(key=="zoom_input"||key=="zoom_mode") {
            v.erase(std::remove_if(v.begin(),v.end(),[](unsigned char c){return std::isspace(c);}),v.end());
            if(key=="zoom_input") {
                if(v=="buttons"||v=="wheel")zoom_buttons=v=="buttons";
            } else if(v=="buttons") {
                legacy_zoom_buttons=true;
                zoom_mode=ZoomMode::wheel;
            } else {
                for(int i=0;i<3;++i)if(v==zoom_settings[i]) {
                    legacy_zoom_buttons=false;
                    zoom_mode=static_cast<ZoomMode>(i);
                }
            }
        }
        if(key=="adsb_in")config.adsb_in=yes;
        if(key=="close_when_takeoff")config.close_when_takeoff=yes;
        if(key=="language") {
            v.erase(std::remove_if(v.begin(),v.end(),[](unsigned char c){return std::isspace(c);}),v.end());
            config.language=parse_menu_language(v);
        }
        if(key=="detail_quality") {
            v.erase(std::remove_if(v.begin(),v.end(),[](unsigned char c){return std::isspace(c);}),v.end());
            for(int i=0;i<6;++i)if(v==detail_quality_settings[i])config.detail_quality=i;
        }
        if(key=="cursor") {
            v.erase(std::remove_if(v.begin(),v.end(),[](unsigned char c){return std::isspace(c);}),v.end());
            for(int i=0;i<4;++i)if(v==cursor_settings[i])config.cursor_style=i;
        }
        if(key=="nd_enabled")config.nd=yes;
        if(key=="test_pattern")config.test=yes;
        if(key=="fms_mcdu2_sampling") {config.with_light=std::atoi(v.c_str())==2;config.fms=yes||config.with_light;}
    }
    if(zoom_mode)config.zoom_mode=*zoom_mode;
    config.zoom_buttons=zoom_buttons.value_or(legacy_zoom_buttons.value_or(config.zoom_buttons));
    OANS_CONFIG("config.ini resolved nd="+std::to_string(config.nd)+" test="+std::to_string(config.test)+" fms="+std::to_string(config.fms)+" simple_stands="+std::to_string(config.simple_stand_names));
    if(in.bad())OANS_CONFIG("config.ini read error; settings may be partial");
    update_stand_names();
    update_cursor_menu();
    update_language_menu();
    for(int i=0;i<6;++i)check_menu_action(34+i,config.detail_quality==i);
    check_menu_action(22,config.status_bar);
    update_zoom_menu();
    check_menu_action(28,config.fms&&!config.with_light);
    check_menu_action(33,config.with_light);
    check_menu_action(31,!config.fms);
    check_menu_action(29,config.adsb_in);
    check_menu_action(32,config.close_when_takeoff);
    traffic_sample_at=0;if(!config.adsb_in)traffic_targets.clear();
    current_surface.clear();
    surface_sample_at=0;
    surface_tracker.reset();
}
bool is_a350() {
    const auto ref=XPLMFindDataRef("sim/aircraft/view/acf_ICAO");
    char code[32]={};
    if(ref)XPLMGetDatab(ref,code,0,31);
    std::string icao(code);
    std::transform(icao.begin(),icao.end(),icao.begin(),[](unsigned char c){return static_cast<char>(std::toupper(c));});
    return icao=="A359"||icao=="A35K";
}
void bind_refs(bool aircraft_refs=true) {
    OANS_TRACE_SCOPE();
    // Provider probing is deferred until the simulator flight loop.
    for(const auto& n:simulator_names)refs[n.first].bind(n.second.c_str());
    if(!aircraft_refs) {
        if(aircraft_backend)for(const auto& n:aircraft_backend->bindings)refs[n.first]=Ref{};
        return;
    }
    const auto* selected=is_a350()?nullptr:aircraft::detect();
    if(!aircraft_probe_complete||selected!=aircraft_backend)aircraft_report_pending=true;
    aircraft_probe_complete=true;
    if(selected!=aircraft_backend) {
        nd_on[0]=nd_on[1]=0;
        mk_range_control.reset();
        if(aircraft_backend)for(const auto& n:aircraft_backend->bindings)refs.erase(n.first);
        fms_port.select(selected?selected->make_fms():nullptr);
        aircraft_backend=selected;profile_ok=aircraft_ok=false;profile::current={};
        update_zoom_menu();
        for(auto& view:views)set_magknight_ranges(view,three_stage_nd());
        fms_bind_at=0;fms_generation_seen=0;model_check_at=0;
    }
    if(aircraft_backend)for(const auto& n:aircraft_backend->bindings)refs[n.first].bind(n.second.c_str());
}
void diagnostics() {
    ++panel_trace_generation; // Refresh inside the next drawable GL callback, never here.
    OANS_TRACE_SCOPE();
    if(config.test)panel_probe_requested=true;
    std::ofstream f(plugin_dir/"interfaces.txt");
    f<<"ToLissOANS "<<version<<" | runtime interface snapshot\nprofile_match="<<profile_ok<<" aircraft_match="<<aircraft_ok
     <<"\n";
    f<<"OANS_POSITION ready="<<aircraft_position_ready()<<" pending="<<airport_position_pending
     <<" first_open="<<first_oans_open<<" manual="<<manual_airport
     <<" airport="<<(airport?airport->icao:"NONE")<<" requested="<<last_requested<<'\n';
    f<<"OANS_PLAN last_consulted="<<plan_airport_selection.last_consulted()
     <<" phase="<<value("plan_phase",0,-1)<<" active="<<last_plan_context<<'\n';
    f<<"OANS_STUS_BAR enabled="<<config.status_bar<<" surface="<<current_surface<<'\n';
    f<<"OANS_EMPTY_MAP message="<<(airport?"NONE":airport_map_loading?"PLEASE WAIT":"ARPT NAV NOT AVAIL")<<'\n';
    if(aircraft_backend)aircraft_backend->diagnostics(f,aircraft_data);
    const auto* alert_airport=displayed_advisory_airport();
    f<<"RWY_AHEAD airport="<<(alert_airport?alert_airport->icao:"NONE")
     <<" low_speed_seconds="<<runway_advisory.low_speed_seconds()<<" count="<<displayed_advisories().size()
     <<" blink="<<advisory_blink()<<" source="<<(advisory_test.active?"TEST":"LIVE")<<'\n';
    for(const auto& hit:displayed_advisories())f<<"RWY_AHEAD runway="<<hit.first<<"-"<<hit.second<<" eta="<<hit.seconds<<" distance="<<hit.distance<<'\n';
    for(int side=0;side<2;++side)f<<"RWY_AHEAD_selection side="<<side<<" runway="<<selected_runway(alert_airport,side)<<'\n';
    f<<"TCAS traffic_icons="<<traffic_targets.size()<<" refresh_at="<<traffic_sample_at<<'\n';
    f<<"ADS_B_IN enabled="<<config.adsb_in<<'\n';
    for(const auto& target:traffic_targets)f<<"ADS_B_TARGET slot="<<target.slot<<" flight="<<target.flight_id
        <<" gs_kt="<<target.ground_speed_kt<<" type="<<target.icao_type<<'\n';
    f<<"OANS_DATABASE cycle="<<airport_database_status.cycle<<" validity="<<airport_database_status.validity
     <<" source=Custom Data/cycle_info.txt\n";
    fms_port.diagnostics(f,XPLMGetElapsedTime(),fms_port.sampling_enabled(config.fms));
    f<<"RWY_AHEAD_TEST active="<<advisory_test.active<<" pending="<<advisory_test.pending<<" steady="<<advisory_test.steady
     <<" airport="<<advisory_test.airport_query<<" runway="<<advisory_test.runway_query<<" message="<<advisory_test.message<<'\n';
    for(int side=0;side<2;++side)f<<"RWY_AHEAD_display side="<<side<<" nd="<<advisory_display_available(side,false)
        <<" pfd="<<advisory_display_available(side,true)<<'\n';
    if(a350_map)for(int side=0;side<3;++side){const auto c=a350_map->cache_stats(side);
        f<<"A350_cache side="<<side<<" builds="<<c.builds<<" hits="<<c.hits<<" last_ms="<<c.last_ms
         <<" mean_ms="<<(c.builds?c.total_ms/c.builds:0)<<'\n';
        for(const auto& label:a350_map->runway_labels(side))
            f<<"runway_label side="<<side<<" pair="<<label.first<<'-'<<label.second<<" selected="<<label.selected
             <<" center="<<label.center.x<<','<<label.center.y<<" visible_start="<<label.start.x<<','<<label.start.y
             <<" visible_end="<<label.end.x<<','<<label.end.y<<'\n';}
    auto names=simulator_names;
    if(aircraft_backend)names.insert(names.end(),aircraft_backend->bindings.begin(),aircraft_backend->bindings.end());
    f<<"AIRCRAFT_BACKEND id="<<(aircraft_backend?aircraft_backend->id:"NONE")
     <<" manufacturer=\""<<(aircraft_backend?aircraft_backend->manufacturer:"UNKNOWN")<<"\"\n";
    f<<"AIRCRAFT_IDENTIFICATION state="<<(!aircraft_probe_complete?"WAITING":aircraft_backend?"IDENTIFIED":"UNSUPPORTED")
     <<" plugin_enabled="<<enabled<<" sim_time="<<XPLMGetElapsedTime()<<'\n';
    for(const auto& n:names) {const auto& r=dr(n.first);f<<n.second<<" present="<<(r.id!=nullptr)<<" type="<<r.type<<" count="<<r.count<<" writable="<<r.writable<<" value="<<r.get()<<'\n';}
    f<<"panel_passes="<<pass_count[0]<<','<<pass_count[1]<<','<<pass_count[2]<<"\nND_clicks="<<hit_count[0]<<','<<hit_count[1]<<'\n';
    f<<"click_projection time="<<click_update_at;
    for(int side=0;side<2;++side) {f<<" side="<<side<<" valid="<<bool(click_inverse[side]);for(auto q:click_quad[side])f<<" xy="<<q.x<<','<<q.y;}
    std::optional<Vec2> mapped_cursor;if(cursor_view>=0)mapped_cursor=pointer_on_map(cursor_view);
    f<<'\n'<<std::setprecision(9)<<"click_context d="<<click_camera_gap<<" source=acf_matrix"
     <<" cursor="<<cursor_view<<" raw_xy="<<cursor_x<<','<<cursor_y
     <<" cursor_age="<<XPLMGetElapsedTime()-cursor_seen
     <<" window="<<click_window_size[0]<<','<<click_window_size[1]
     <<" screen="<<click_screen_bounds[0]<<','<<click_screen_bounds[1]<<','<<click_screen_bounds[2]<<','<<click_screen_bounds[3]
     <<" mapped="<<bool(mapped_cursor);
    if(mapped_cursor)f<<' '<<mapped_cursor->x<<','<<mapped_cursor->y;
    f<<"\nclick_world_used";for(double v:click_world_used)f<<' '<<v;
    f<<"\nclick_acf_used";for(double v:click_acf_used)f<<' '<<v;
    f<<"\nclick_projection_used";for(double v:click_projection_used)f<<' '<<v;
    f<<std::setprecision(6)<<'\n';
    for(int i=0;i<3;++i) {
        const auto& p=panel_trace[i];
        f<<"gauge_capture pass="<<i<<" time="<<p.time<<" sampled_at="<<p.sampled_at
         <<" sample_generation="<<p.sample_generation<<" requested_generation="<<panel_trace_generation
         <<" bounds="<<p.bounds[0]<<','<<p.bounds[1]<<','<<p.bounds[2]<<','<<p.bounds[3]
         <<" viewport="<<p.viewport[0]<<','<<p.viewport[1]<<','<<p.viewport[2]<<','<<p.viewport[3]
         <<" draw_target="<<p.target[0]<<','<<p.target[1]<<','<<p.target[2]<<','<<p.target[3]
         <<" cull="<<p.cull<<" logic="<<p.logic<<" stencil="<<p.stencil
         <<" polygon="<<p.polygon[0]<<','<<p.polygon[1]<<" blend_equation="<<p.blend_equation
         <<" program="<<p.program<<" vao="<<p.vao<<" vbo="<<p.vbo
         <<" scissor_on="<<p.scissor_on<<" scissor="<<p.scissor[0]<<','<<p.scissor[1]<<','<<p.scissor[2]<<','<<p.scissor[3]
         <<" submitted="<<p.submitted[0]<<','<<p.submitted[1]<<" blocked="<<p.blocked[0]<<'|'<<p.blocked[1]<<'\n';
        for(int side=0;side<2;++side)f<<"gauge_projected pass="<<i<<" side="<<side<<" rect="<<p.projected[side][0]<<','<<p.projected[side][1]<<','<<p.projected[side][2]<<','<<p.projected[side][3]<<'\n';
    }
    for(int side=0;side<2;++side) {
        const auto box=oans_hit_box(side);
        f<<"ND_state side="<<side<<" enabled="<<nd_on[side]<<" blocked="<<nd_blocked(side)<<'\n';
        f<<"OANS_switch side="<<side<<" visible="<<(nd_overlay_blocked(side)[0]=='\0'&&oans_switch_visible(side))<<" checked="<<(three_stage_nd()?nd_on[side]==2:bool(nd_on[side]))
         <<" display_mode="<<nd_on[side]<<" overlay_available="<<(nd_overlay_blocked(side)[0]=='\0')
         <<" bounds="<<box.l<<','<<box.b<<','<<box.r<<','<<box.t<<" physical_aspect="<<nd_aspect(side)
         <<" vertical_offset_px="<<oans_vertical_offset<<" horizontal_offset_px="<<oans_horizontal_offset<<'\n';
    }
    for(int i=0;i<3;++i)f<<"view="<<i<<" panel="<<static_cast<int>(views[i].panel)<<" range_nm="<<views[i].range_nm
        <<" follow="<<views[i].follow<<" query="<<views[i].query<<" search_results="<<views[i].results.size()
        <<" airport_mode="<<views[i].airport_mode<<" initial="<<views[i].initial
        <<" candidate="<<(views[i].selection>=0&&views[i].selection<int(views[i].results.size())?views[i].results[views[i].selection].icao:"NONE")
        <<" menu="<<views[i].menu<<" editing="<<views[i].editing<<" crosses="<<views[i].crosses.size()<<" flags="<<views[i].flags.size()
        <<" center="<<views[i].center.x<<','<<views[i].center.y<<" cursor="<<(cursor_view==i)
        <<" airport_first="<<views[i].airport_first<<" airport_dropdown="<<views[i].airport_dropdown<<" initial_first="<<views[i].initial_first
        <<" feature_kind="<<views[i].feature_kind<<" feature_selection="<<views[i].feature_selection<<" feature_first="<<views[i].feature_first
        <<" feature_dropdown="<<views[i].feature_dropdown<<" feature_initial_dropdown="<<views[i].feature_initial_dropdown
        <<" confirmed_airport="<<(views[i].confirmed_airport?views[i].confirmed_airport->icao:"NONE")<<" airport_modifying="<<views[i].airport_modifying
        <<" not_in_plan="<<(airport&&airport_outside_active_plan(fms_port.plan(),airport->icao))
        <<" oans_mode="<<(i<2?nd_mode(i):4)<<'\n';
    aircraft_report_pending=false;
    log("Interface report saved: "+(plugin_dir/"interfaces.txt").u8string());
}
void nearest_airport();
void inspect_model() {
    OANS_TRACE_SCOPE();
    const bool previous_profile=profile_ok,previous_ready=aircraft_ok;
    char name[512]={},path[2048]={};XPLMGetNthAircraftModel(0,name,path);
    const auto acf_path=std::filesystem::u8path(path);
    aircraft_dir=acf_path.parent_path();
    char icao[32]={};if(dr("icao").id)XPLMGetDatab(dr("icao").id,icao,0,31);
    std::string profile_error;
    const std::string aircraft_icao(icao);
    route_minimum_class=aircraft_limits::taxiway_class(route_key(aircraft_icao));
    zoom_profile=efis_zoom::inspect(aircraft_dir,aircraft_backend?aircraft_backend->id:"",aircraft_icao,acf_path);
    if(aircraft_backend && std::strcmp(aircraft_backend->id,"toliss")==0 && (aircraft_icao=="A320"||aircraft_icao=="A20N"))
        log(zoom_profile.installed()?"A320 EFIS ZOOM detected":"A320 EFIS ZOOM absent or incomplete, using legacy ND controls");
    const auto envelope=aircraft_geometry::load_envelope(aircraft_backend?aircraft_backend->id:"",aircraft_icao,acf_path);
    runway_advisory.set_envelope(envelope);
    log("RWY AHEAD envelope family="+std::string(aircraft_backend?aircraft_backend->id:"NONE")+
        " ICAO="+aircraft_icao+" nose_m="+std::to_string(envelope.nose)+" tail_m="+std::to_string(envelope.tail)+
        " half_span_m="+std::to_string(envelope.half_span)+" fallback_a320="+(envelope.fallback?"1":"0"));
    log("Aircraft manufacturer=\""+std::string(aircraft_backend?aircraft_backend->manufacturer:"UNKNOWN")+
        "\" family="+(aircraft_backend?aircraft_backend->id:"NONE")+" ICAO="+aircraft_icao+" model="+name);
    OANS_CONFIG("Aircraft model="+std::string(name)+" path="+path+" ICAO="+aircraft_icao);
    const double minimum=minimum_runway_length(aircraft_icao);
    const double width=minimum_runway_width(aircraft_icao);
    if(minimum!=airport_minimum_runway||width!=airport_minimum_width) {
        filtered_airport_index=minimum==0&&width==0?AirportProximityIndex{}:
            AirportProximityIndex(filter_airport_index(unfiltered_airport_index.entries(),minimum,width));
        airport_minimum_runway=minimum;
        airport_minimum_width=width;
        log("Airport database requires one runway at least "+std::to_string(static_cast<int>(minimum))+" m long and "+std::to_string(static_cast<int>(width))+" m wide ("+aircraft_icao+")");
        if(index_ready) {
            nearest_airport();runway_advisory.reset();advisory_airport.reset();advisory_choose_at=0;
            std::lock_guard<std::mutex> lock(db_mutex);
            advisory_request.reset();pending_advisory.reset();advisory_requested.clear();
        }
    }
    std::filesystem::path loaded_profile;
    profile_ok=aircraft_backend&&aircraft_backend->load_profile&&
        aircraft_backend->load_profile(plugin_dir/"config"/aircraft_backend->id,std::filesystem::u8path(path),aircraft_icao,loaded_profile,profile_error);
    if(aircraft_backend&&!aircraft_backend->load_profile)profile_error="No cockpit display profile for this backend";
    if(!aircraft_backend) {profile::current={};profile_error="No supported aircraft backend detected";}
    if(profile_ok)log("Loaded aircraft profile: "+loaded_profile.u8string());
    aircraft_ok=profile_ok&&aircraft_backend->ready(aircraft_data);
    if(profile_ok!=previous_profile||aircraft_ok!=previous_ready)aircraft_report_pending=true;
    if(!profile_ok)log(profile_error);
    OANS_CONFIG("Profile result valid="+std::to_string(profile_ok)+" path="+loaded_profile.u8string()+" aircraft_interfaces_ready="+std::to_string(aircraft_ok)+" error="+profile_error);
    status=profile_ok?"AIRCRAFT PROFILE LOADED: "+std::string(icao):
        aircraft_backend&&aircraft_backend->fms_without_display?"FMS ONLY: "+std::string(icao):
        "ND BLOCKED: AIRCRAFT PROFILE MISSING OR INVALID";
    log(status+" ("+name+")");
}
void select_runway(int i) {
    OANS_TRACE_SCOPE();
    if(!airport||airport->runways.empty())return;
    runway_index=(i+static_cast<int>(airport->runways.size()))%airport->runways.size();
    status="RWY "+airport->runways[runway_index].name+" SELECTED";log(status);
}
void release_input() {
    input_owner=-1;captured_view=-1;
    for(int i=0;i<3;++i) {views[i].editing=false;gestures[i].clear();}
    XPLMTakeKeyboardFocus(nullptr);
}
void focus_airport(int id) {
    if(input_owner>=0&&input_owner!=id)release_input();
    XPLMTakeKeyboardFocus(id==2?window:mouse_window);
    input_owner=id;for(int i=0;i<3;++i)views[i].editing=i==id;
}
void refresh_search(int id) {
    search_airports(views[id],active_airport_index().entries(),value("lat"),value("lon"));
    search_built[id]=index_ready;
}
void open_panel(int id,Panel panel) {
    if(input_owner>=0)release_input();
    // Panel commands must not bypass the crew's OANS checkbox.
    if(id<2&&panel!=Panel::closed&&nd_blocked(id)[0]) {status=nd_blocked(id);return;}
    auto& s=views[id];s.panel=panel;s.menu=false;
    s.initial_dropdown=s.airport_dropdown=false;
    s.feature_dropdown=s.feature_initial_dropdown=false;
    if(panel!=Panel::closed)s.last_panel=panel;
    if(panel==Panel::airport) {
        if(!s.confirmed_airport&&!s.airport_modifying&&s.query.empty()) {
            if(airport) {
                s.confirmed_airport=find_airport(active_airport_index().entries(),airport->icao);
                select_airport_candidate(s,active_airport_index().entries(),airport->icao);
            }
        }
        refresh_search(id);focus_airport(id);
    }
    log("ND UI view="+std::to_string(id)+" panel="+std::to_string(static_cast<int>(panel)));
}
bool landing_airport_pending=false,landing_airport_locked=false;
void nearest_airport() {
    airborne_open_pending=false;airborne_open_locked=false;
    landing_airport_locked=false;landing_airport_pending=false;
    route_pending_icao.clear();route_pending_query.clear();
    release_input();status="NEAREST AIRPORT MODE";manual_airport=false;airport.reset();a350_map.reset();
    runway_index=-1;choose_at=0;airport_position_pending=true;
    {
        std::lock_guard<std::mutex> lock(db_mutex);
        airport_map_loading=true;request.reset();last_requested.clear();pending_airport.reset();pending_map.reset();
        pending_map_note.clear();pending_map_icao.clear();pending_map_is_building_refresh=false;worker_error.clear();
    }
    for(auto& items:map_features)items.clear();
    for(int i=0;i<3;++i) {
        auto& s=views[i];s.follow=true;s.center={};s.crosses.clear();s.flags.clear();
        s.feature_selection=-1;s.feature_dropdown=s.feature_initial_dropdown=false;s.feature_first=0;s.feature_initial='-';
        s.results.clear();s.selection=-1;s.query.clear();s.confirmed_airport.reset();s.airport_modifying=false;search_built[i]=false;
    }
    status="WAITING FOR AIRCRAFT POSITION";
}
void confirm_first_oans_position() {
    if(!first_oans_open)return;
    first_oans_open=false;
    // An explicit selection in this flight still belongs to the crew.
    if(!manual_airport&&!advisory_test.active&&!advisory_test.pending)nearest_airport();
}
bool magknight_can_open() {
    const bool ground_available=dr("ground").numeric(0)&&dr("ground").numeric(1)&&dr("ground").numeric(2);
    const bool ground=value("ground",0)>0||value("ground",1)>0||value("ground",2)>0;
    const double range=dr("range0").numeric()?value("range0",0,-1):-1;
    return magknight::can_open(ground_available,ground,range);
}
void toggle_nd(int side) {
    if(three_stage_nd()&&!nd_on[side]&&!magknight_can_open())return;
    const bool opening=!nd_on[side]&&!nd_on[1-side];
    nd_on[side]=three_stage_nd()?magknight::display::next_mode(nd_on[side]):!nd_on[side];
    if(!nd_on[side])oans_arc[side]=false;
    if(nd_on[side]) {
        confirm_first_oans_position();
        const double phase=value("plan_phase",0,-1);
        const bool plan=plan_airport_supported()&&(nd_mode(0)==4||nd_mode(1)==4||
            (window&&XPLMGetWindowIsVisible(window)));
        if(opening&&!plan&&plan_airport_supported()&&dr("plan_phase").numeric()&&
           std::isfinite(phase)&&phase>=5&&phase<=10&&std::floor(phase)==phase&&
           !manual_airport&&!advisory_test.active&&!advisory_test.pending) {
            nearest_airport();airborne_open_pending=true;
        }
    }
}
int oans_ecam_phase=0;
void update_magknight_range() {
    if(!three_stage_nd()||!aircraft_ok) {mk_range_control.reset();return;}
    const bool ground=value("ground",0)>0||value("ground",1)>0||value("ground",2)>0;
    const auto& selector=dr("mk_range_selector");
    const bool valid=dr("ground").numeric(2)&&selector.numeric()&&selector.writable&&(selector.type&xplmType_Int);
    const double raw=value("mk_range_selector",0,-1);
    if(!std::isfinite(raw)||raw<0||raw>9||std::floor(raw)!=raw) {
        mk_range_control.update(false,false,-1,false);return;
    }
    const auto change=mk_range_control.update(valid,ground,static_cast<int>(raw),views[0].range_nm>=5);
    if(change.open) {
        if(!nd_on[0]&&!magknight_can_open()) {mk_range_control.reset();return;}
        if(!nd_on[0])toggle_nd(0);
        if(!nd_on[1])toggle_nd(1);
        views[0].range_nm=5;views[1].range_nm=5;
        log("MAGKNIGHT ground OANS auto open at 5 NM");
    }
    if(change.close) {
        nd_on[0]=nd_on[1]=0;oans_arc[0]=oans_arc[1]=false;
        log("MAGKNIGHT ground OANS auto close");
    }
    if(change.zoom_in) {zoom(views[0],true);zoom(views[1],true);}
    if(change.zoom_out) {zoom(views[0],false);zoom(views[1],false);}
    if(change.reset_selector)XPLMSetDatai(selector.id,1);
}
void update_ecam_oans() {
    if(!aircraft_ok||!plan_airport_supported()) {
        oans_ecam_phase=0;landing_airport_pending=false;landing_airport_locked=false;return;
    }
    const bool toliss=std::strcmp(aircraft_backend->id,"toliss")==0;
    const auto ref=XPLMFindDataRef(toliss?"AirbusFBW/ECAMFlightPhase":"laminar/A333/data/flight_phase");
    const int type=ref?XPLMGetDataRefTypes(ref):0;
    const double raw_phase=type&xplmType_Double?XPLMGetDatad(ref):
        type&xplmType_Float?XPLMGetDataf(ref):type&xplmType_Int?XPLMGetDatai(ref):0;
    const int phase=std::isfinite(raw_phase)&&raw_phase>=1&&raw_phase<=10&&std::floor(raw_phase)==raw_phase?
        static_cast<int>(raw_phase):0;
    const bool landing=oans_ecam_phase==7&&phase==8;
    const bool takeoff=oans_ecam_phase==4&&phase==5;
    oans_ecam_phase=phase;
    if(takeoff) {landing_airport_locked=false;landing_airport_pending=false;}
    if(takeoff&&config.close_when_takeoff) {
        release_input();
        nd_on[0]=nd_on[1]=false;
        oans_arc[0]=oans_arc[1]=false;
        log("ECAM 4->5: auto OANS OFF (both sides)");
    }
    if(!landing)return;
    double landing_range=1;
    std::string landing_runway="UNKNOWN (fallback 1 NM)";
    if(aircraft_position_ready()&&dr("psi").numeric()&&std::isfinite(value("psi"))) {
        // Ownship geometry, never the FMS arrival runway, selected map runway,
        // test advisory or airport's longest runway. The displayed airport is
        // only a fallback when its physical rectangle actually contains us.
        for(const auto* a:{advisory_airport.get(),airport.get()})if(a) {
            const auto position=local(value("lat"),value("lon"),a->lat,a->lon);
            if(const auto* r=runway_at(*a,position,value("psi"))) {
                const auto size=r->length();
                landing_range=size<=2500?.5:1;
                landing_runway=a->icao+" "+r->name+"/"+r->reciprocal+" length_m="+std::to_string(size);
                break;
            }
        }
    }
    log("ECAM 7->8: actual landing runway="+landing_runway);
    for(int side=0;side<2;++side)if(!nd_on[side]) {
        // Both Airbus overlays require physical 10 NM; OANS uses its own scale.
        const auto& selector=dr((toliss?"range":"range_selector")+std::to_string(side));
        // Position 0 is 10 NM on these Airbus selectors. LR's NM readouts are read-only.
        selector.set_detent(0);
        toggle_nd(side);
        oans_arc[side]=true;
        views[side].range_nm=landing_range;views[side].follow=true;views[side].orientation=-1;
        std::ostringstream range_label;range_label<<landing_range;
        log("ECAM 7->8: auto OANS side="+std::to_string(side)+" range="+range_label.str()+" NM mode=ARC");
    }
    landing_airport_pending=true;
}
void display_airport(int id) {
    auto& s=views[id];
    if(s.selection<0||s.selection>=static_cast<int>(s.results.size())) {status="SELECT AIRPORT FROM RESULTS";return;}
    // The result carries the canonical 1302 identity and its original source offset.
    const auto entry=s.results[s.selection];confirm_airport_candidate(s);release_input();status="AIRPORT CHANGED";
    landing_airport_pending=false;landing_airport_locked=false;
    manual_airport=true;airport_position_pending=false;request_airport(entry);status="LOADING "+entry.icao;
    s.menu=false;
    s.initial_dropdown=s.airport_dropdown=false;
}
UiModel ui_model(Panel panel=Panel::closed) {
    UiModel m;m.index_ready=index_ready;m.profile=profile_ok;m.manual=manual_airport;
    m.bottom_inset=status_bar_height();m.scale_button=zoom_uses_buttons()&&!config.test;
    for(int i=0;i<4;++i)m.features[i]=&map_features[i];
    if(panel==Panel::closed)return m;
    m.database=airport_database_status;
    m.status=status;
    const auto& plan=fms_port.plan();m.fms_status=fms_port.status();
    if(panel==Panel::airport&&plan.observed&&index_ready) {
        const auto& index=active_airport_index();
        if(index.contains_icao(plan.origin.airport))m.fms_origin=plan.origin.airport;
        if(index.contains_icao(plan.destination.airport))m.fms_destination=plan.destination.airport;
        if(index.contains_icao(plan.alternate))m.fms_alternate=plan.alternate;
    }
    if(airport) {m.code=(airport->icao_explicit?"":"IDENT ")+airport->icao+(airport->iata.empty()?"":" "+airport->iata);m.name=airport->name;m.runways=static_cast<int>(airport->runways.size());
        m.pavements=static_cast<int>(airport->pavements.size());m.stands=static_cast<int>(airport->stands.size());m.taxiways=static_cast<int>(airport->edges.size());
        if(a350_map){const auto st=a350_map->stats();m.terminals=st.terminals;m.buildings=st.buildings;}}
    if(index_ready)m.airports=static_cast<int>(active_airport_index().entries().size());
    if(airport&&runway_index>=0)m.runway=airport->runways[runway_index].name;
    return m;
}
void ui_action(int id,UiAction action,int arg=0) {
    auto& s=views[id];s.menu=false;s.wheel={};
    switch(action) {
        case UiAction::map_data:open_panel(id,Panel::map_data);break;
        case UiAction::airport:open_panel(id,Panel::airport);break;
        case UiAction::status:open_panel(id,Panel::status);break;
        case UiAction::close:open_panel(id,Panel::closed);break;
        case UiAction::focus:begin_airport_modification(s);s.initial_dropdown=s.airport_dropdown=false;focus_airport(id);break;
        case UiAction::clear:begin_airport_modification(s);s.query.clear();refresh_search(id);focus_airport(id);break;
        case UiAction::backspace:if(!s.query.empty()) {begin_airport_modification(s);s.query.pop_back();}refresh_search(id);focus_airport(id);break;
        case UiAction::character:
            if(s.query.size()<40) {begin_airport_modification(s);s.query+=static_cast<char>(std::toupper(static_cast<unsigned char>(arg)));refresh_search(id);}
            focus_airport(id);break;
        case UiAction::result:
            if(arg>=0&&arg<int(s.results.size())) {
                s.selection=arg;confirm_airport_candidate(s);s.airport_dropdown=s.initial_dropdown=false;release_input();
            }break;
        case UiAction::previous_page:scroll_airports(s,-3);break;
        case UiAction::next_page:scroll_airports(s,3);break;
        case UiAction::display_airport:display_airport(id);break;
        case UiAction::fms_airport: {
            const auto model=ui_model(Panel::airport);const auto code=arg==0?model.fms_origin:arg==1?model.fms_destination:model.fms_alternate;
            if(code.empty())break;
            const auto entry=find_airport(active_airport_index().entries(),code);
            if(entry) {s.query.clear();s.results={*entry};s.selection=0;display_airport(id);}
            break;
        }
        case UiAction::nearest:nearest_airport();s.panel=Panel::closed;break;
        case UiAction::runway_previous:select_runway(runway_index-1);break;
        case UiAction::runway_next:select_runway(runway_index+1);break;
        case UiAction::zoom_in:if(zoom_uses_buttons())zoom(s,true);break;
        case UiAction::zoom_out:if(zoom_uses_buttons())zoom(s,false);break;
        case UiAction::center:s.follow=true;break;
        case UiAction::add_cross:if(s.crosses.size()<100)s.crosses.push_back(s.context_world);break;
        case UiAction::add_flag:if(s.flags.size()<100)s.flags.push_back(s.context_world);break;
        case UiAction::erase_crosses:s.crosses.clear();break;
        case UiAction::erase_flags:s.flags.clear();break;
        case UiAction::orient:s.orientation=s.orientation==1?-1:s.orientation+1;break;
        case UiAction::report:diagnostics();break;
        case UiAction::none:case UiAction::dropdown_background:case UiAction::dropdown_thumb:case UiAction::landing_shift:break;
        case UiAction::airport_scroll:scroll_airports(s,arg);break;
        case UiAction::initial_scroll:scroll_initials(s,ui_model(),false,arg);break;
        case UiAction::panel_toggle:open_panel(id,s.panel==Panel::closed?s.last_panel:Panel::closed);break;
        case UiAction::keyboard_toggle:s.keyboard=!s.keyboard;if(s.keyboard)focus_airport(id);else release_input();break;
        case UiAction::feature_kind:
            s.feature_kind=std::clamp(arg,0,3);s.feature_selection=-1;s.feature_first=0;s.feature_initial='-';
            s.feature_dropdown=s.feature_initial_dropdown=false;break;
        case UiAction::feature_list:
            if(s.feature_kind>=0&&s.feature_kind<4&&!map_features[s.feature_kind].empty()) {
                s.feature_dropdown=!s.feature_dropdown;s.feature_initial_dropdown=false;
                if(s.feature_selection>=0)s.feature_first=s.feature_selection;
                scroll_map_features(s,ui_model(),0);
            }break;
        case UiAction::feature_select:
            if(s.feature_kind>=0&&s.feature_kind<4&&arg>=0&&arg<int(map_features[s.feature_kind].size())) {
                s.feature_selection=arg;s.context_world=map_features[s.feature_kind][arg].pos;s.feature_dropdown=false;
                const auto& name=map_features[s.feature_kind][arg].name;
                const char c=name.empty()?'#':static_cast<char>(std::toupper(static_cast<unsigned char>(name[0])));
                s.feature_initial=s.feature_kind==0?'-':c>='A'&&c<='Z'?c:'#';
            }break;
        case UiAction::feature_center:
            if(s.feature_kind>=0&&s.feature_kind<4&&s.feature_selection>=0&&s.feature_selection<int(map_features[s.feature_kind].size())) {s.center=map_features[s.feature_kind][s.feature_selection].pos;s.follow=false;}break;
        case UiAction::feature_previous:scroll_map_features(s,ui_model(),-3);break;
        case UiAction::feature_next:scroll_map_features(s,ui_model(),3);break;
        case UiAction::feature_scroll:scroll_map_features(s,ui_model(),arg);break;
        case UiAction::feature_initial_scroll:scroll_initials(s,ui_model(),true,arg);break;
        case UiAction::feature_initial_list:
            if(s.feature_kind>0&&s.feature_kind<4&&!map_features[s.feature_kind].empty()) {
                s.feature_initial_dropdown=!s.feature_initial_dropdown;s.feature_dropdown=false;
                const auto letters=map_feature_initials(s,ui_model());
                const auto at=letters.find(s.feature_initial);
                s.feature_initial_first=at==std::string::npos?0:int(at);
                scroll_initials(s,ui_model(),true,0);s.wheel={};
            }break;
        case UiAction::feature_initial_select:locate_map_feature_initial(s,ui_model(),static_cast<char>(arg));break;
        case UiAction::airport_mode: {
            const auto code=s.selection>=0&&s.selection<int(s.results.size())?s.results[s.selection].icao:"";
            begin_airport_modification(s);release_input();s.airport_mode=std::clamp(arg,0,2);s.query.clear();s.initial_dropdown=s.airport_dropdown=false;
            select_airport_candidate(s,active_airport_index().entries(),code);search_airports(s,active_airport_index().entries(),0,0);
            break;
        }
        case UiAction::initial_list: {
            begin_airport_modification(s,true);release_input();s.initial_dropdown=!s.initial_dropdown;s.airport_dropdown=false;
            const auto at=s.airport_initials.find(s.initial);
            s.initial_first=at==std::string::npos?0:int(at);
            scroll_initials(s,ui_model(),false,0);s.wheel={};break;
        }
        case UiAction::airport_list:
            begin_airport_modification(s);release_input();s.query.clear();refresh_search(id);s.airport_dropdown=!s.airport_dropdown;s.initial_dropdown=false;break;
        case UiAction::initial_previous:case UiAction::initial_next:case UiAction::initial_select: {
            begin_airport_modification(s);release_input();s.query.clear();
            const auto& letters=s.airport_initials;
            if(letters.empty())break;
            auto at=letters.find(s.initial);if(at==std::string::npos)at=0;
            if(action==UiAction::initial_previous&&at>0)s.initial=letters[at-1];
            else if(action==UiAction::initial_next&&at+1<letters.size())s.initial=letters[at+1];
            else if(action==UiAction::initial_select&&letters.find(static_cast<char>(arg))!=std::string::npos)s.initial=static_cast<char>(arg);
            refresh_search(id);locate_airport_initial(s,s.initial);
            s.initial_dropdown=false;s.airport_dropdown=true;break;
        }
    }
}

void graphics() {XPLMSetGraphicsState(0,0,0,0,1,0,0);}
void restore_graphics(const int* s,int texture) {
    XPLMSetGraphicsState(s[0],s[1],s[2],s[3],s[4],s[5],s[6]);
    XPLMBindTexture2d(texture,0);
}
void color(const float* c) {glColor3d(c[0]*render_gain,c[1]*render_gain,c[2]*render_gain);}
void line(Vec2 a,Vec2 b,const float* c,float width=1) {graphics();color(c);glLineWidth(width);glBegin(GL_LINES);glVertex2d(a.x,a.y);glVertex2d(b.x,b.y);glEnd();}
void rect(double l,double b,double r,double t,const float* c) {graphics();color(c);glBegin(GL_QUADS);glVertex2d(l,b);glVertex2d(r,b);glVertex2d(r,t);glVertex2d(l,t);glEnd();}
double map_text_width(const std::string& value,double size) {return map_font.width(value,size)/render_aspect;}
void text(double x,double y,const std::string& s,const float* c=white,double max_width=-1,double size=18,bool ellipsis=true) {
    float rgb[3]={static_cast<float>(c[0]*render_gain),static_cast<float>(c[1]*render_gain),static_cast<float>(c[2]*render_gain)};
    if(map_text&&map_font.ready()&&map_font.upload(XPLMGenerateTextureNumbers,XPLMBindTexture2d)) {
        XPLMSetGraphicsState(0,1,0,0,1,0,0);XPLMBindTexture2d(map_font.texture(),0);
        glPushMatrix();glTranslated(x,0,0);glScaled(1/render_aspect,1,1);
        map_font.draw(0,y,s,rgb,(max_width<0?std::max(0.0,594-x):max_width)*render_aspect,size,ellipsis);
        glPopMatrix();graphics();return;
    }
    XPLMDrawString(rgb,static_cast<int>(x),static_cast<int>(y),s.c_str(),nullptr,xplmFont_Basic);
}
using MapTransform=MapProjection;
MapTransform transform(int id) {
    const auto& view=views[id];MapTransform m;
    int mode=id<2?nd_mode(id):4;
    if(airport) {
        Vec2 ac=local(value("lat"),value("lon"),airport->lat,airport->lon);
        // Follow ownship across the airport, irrespective of distance from
        // the first runway endpoint used as the local coordinate origin.
        if(aircraft_position_ready(id<2?id:-1)&&
           (mode!=4||(!manual_airport&&!plan_airport_supported())||length(ac)<60000))m.center=ac;
        else if(runway_index>=0) {const auto& r=airport->runways[runway_index];m.center=(r.start+r.end)*.5;}
    }
    if(!view.follow)m.center=view.center;
    bool heading=view.orientation<0?(mode==2||mode==3):view.orientation==1;
    auto viewport=map_viewport(mode,view.panel!=Panel::closed,panel_height(view.panel));
    // The separate map window retains its existing layout; these dimensions
    // are calibrated against the aircraft's ND, not the desktop window.
    if(id>=2){viewport.anchor={300,285};viewport.radius=245;}
    m.anchor=viewport.anchor;m.radius=viewport.radius;m.bottom=viewport.bottom;
    const double aspect=nd_aspect(id);m.width=600*aspect;
    m.radius*=std::min(1.0,aspect);
    if(id<2&&three_stage_nd()&&nd_on[id]==1&&mode==3) m.radius=420;
    const bool mk_full_plan=id<2&&three_stage_nd()&&nd_on[id]==2&&mode==4;
    if(mk_full_plan) {m.anchor.y=300;m.radius=230;}
    if(mode==3)m.anchor.y=(id<2&&three_stage_nd()&&nd_on[id]==2?520:500)-m.radius;
    m.bottom+=status_bar_height();
    m.scale=m.radius/(view.range_nm*1852*(mk_full_plan?.5:1));m.angle=heading?value("psi")*pi/180:0;return m;
}
void filter_aircraft_controls(int id,UiFrame& frame) {
    if(id>=2||!three_stage_nd()||!nd_on[id])return;
    frame.controls.erase(std::remove_if(frame.controls.begin(),frame.controls.end(),[](const UiControl& c) {
        return c.action==UiAction::panel_toggle ||
            (c.action==UiAction::center&&c.label=="CENTER ACFT");
    }),frame.controls.end());
}
void draw_controls(int id) {
    OANS_TRACE_SCOPE();
    const float fill[]={.102f,.102f,.102f},edge[]={.55f,.55f,.55f},selected[]={.235f,.235f,.235f},dim[]={.65f,.65f,.68f};
    auto frame=nd_controls(views[id],ui_model(views[id].panel));
    filter_aircraft_controls(id,frame);
    const float status_bg[]={.40f,.40f,.48f},yellow[]={1,1,0},black[]={0,0,0};
    auto selector_text=[&](const UiControl& c,double x,double y,double width,double cap,const float* normal) {
        if(c.enabled&&c.highlight) {
            rect(x-2,y-2,x+std::min(width,map_text_width(c.label,cap))+2,y+cap+2,cyan);
            text(x,y,c.label,black,width,cap);
        } else text(x,y,c.label,c.enabled?(c.pending?yellow:normal):dim,width,cap);
    };
    for(const auto& b:frame.backgrounds)rect(b.l,b.b,b.r,b.t,frame.status_style?status_bg:selected);
    for(const auto& b:frame.rules)rect(b.l,b.b,b.r,b.t,white);
    // Expanded CITY menu must cover the airport details underneath it.
    for(const auto& t:frame.texts)text(t.at.x,t.at.y,t.text,t.colour==1?amber:t.colour==2?green:t.colour==3?yellow:white,t.width,t.size);
    for(const auto& c:frame.controls) {
        const auto& b=c.box;
        if(c.action==UiAction::close&&c.label=="X") {
            rect(b.l,b.b,b.r,b.t,white);rect(b.l+1,b.b+1,b.r-1,b.t-1,status_bg);
            graphics();glColor3fv(white);glLineWidth(2);glBegin(GL_LINES);
            glVertex2d(b.l+5,b.b+5);glVertex2d(b.r-5,b.t-5);
            glVertex2d(b.l+5,b.t-5);glVertex2d(b.r-5,b.b+5);glEnd();continue;
        }
        if(c.action==UiAction::zoom_in||c.action==UiAction::zoom_out) {
            rect(b.l,b.b,b.r,b.t,white);rect(b.l+1,b.b+1,b.r-1,b.t-1,status_bg);
            const Vec2 middle{(b.l+b.r)*.5,(b.b+b.t)*.5};
            const float* colour=c.enabled?white:dim;
            line({middle.x-5,middle.y},{middle.x+5,middle.y},colour,2);
            if(c.action==UiAction::zoom_in)line({middle.x,middle.y-5},{middle.x,middle.y+5},colour,2);
            continue;
        }
        if(c.action==UiAction::dropdown_background) {
            rect(b.l,b.b,b.r,b.t,white);rect(b.l+1,b.b+1,b.r-1,b.t-1,status_bg);continue;
        }
        if(c.action==UiAction::airport_scroll||c.action==UiAction::initial_scroll||c.action==UiAction::feature_scroll||c.action==UiAction::feature_initial_scroll||c.action==UiAction::dropdown_thumb) {
            rect(b.l,b.b,b.r,b.t,dim);
            if(c.action==UiAction::dropdown_thumb) {
                rect(b.l,b.b,b.r,b.t,white);rect(b.l+1,b.b+1,b.r-1,b.t-1,status_bg);
            }
            continue;
        }
        if(c.action==UiAction::result||c.action==UiAction::initial_select||c.action==UiAction::feature_select||c.action==UiAction::feature_initial_select) {
            rect(b.l,b.b,b.r,b.t,c.selected?cyan:status_bg);
            if(c.selected)rect(b.l+2,b.b+2,b.r-2,b.t-2,status_bg);
            text(b.l+5,(b.b+b.t)/2-6,c.label,white,b.r-b.l-10,12,false);continue;
        }
        const bool dropdown=c.action==UiAction::initial_list||c.action==UiAction::feature_list||c.action==UiAction::feature_initial_list;
        const bool arrow_button=c.action==UiAction::airport_list||c.action==UiAction::panel_toggle||(c.action==UiAction::close&&c.label!="X")||c.action==UiAction::initial_previous||c.action==UiAction::initial_next;
        if(dropdown||arrow_button) {
            // Reference dropdown: white outline, dark value field, purple-grey
            // arrow compartment and a white filled triangle (no text glyph).
            const float* border=c.enabled?white:dim;
            rect(b.l,b.b,b.r,b.t,border);
            rect(b.l+2,b.b+2,b.r-2,b.t-2,dropdown?fill:status_bg);
            const double split=dropdown?b.r-(c.action==UiAction::initial_list||c.action==UiAction::feature_initial_list?20:24):b.l;
            if(dropdown) {
                rect(split,b.b+2,b.r-2,b.t-2,status_bg);
                rect(split,b.b+2,split+1,b.t-2,border);
                const double cap=12,width=map_text_width(c.label,cap);
                selector_text(c,b.l+std::max(4.0,(split-b.l-width)/2),(b.b+b.t)/2-cap/2,split-b.l-8,cap,green);
            }
            const double x=(split+b.r)/2,y=(b.b+b.t)/2;
            graphics();glColor3fv(border);glBegin(GL_TRIANGLES);
            if(c.action==UiAction::initial_previous) {glVertex2d(x+3,y+6);glVertex2d(x+3,y-6);glVertex2d(x-5,y);}
            else if(c.action==UiAction::initial_next) {glVertex2d(x-3,y+6);glVertex2d(x-3,y-6);glVertex2d(x+5,y);}
            else if(c.action==UiAction::panel_toggle&&views[id].panel==Panel::closed) {glVertex2d(x-6,y-3);glVertex2d(x+6,y-3);glVertex2d(x,y+5);}
            else {glVertex2d(x-6,y+3);glVertex2d(x+6,y+3);glVertex2d(x,y-5);}
            glEnd();continue;
        }
        if(c.action==UiAction::airport_mode||c.action==UiAction::feature_kind) {
            const float* colour=c.selected?cyan:white;
            graphics();
            if(c.selected) {
                glColor3fv(cyan);glBegin(GL_TRIANGLE_FAN);
                glVertex2d(b.l+8,(b.b+b.t)/2);
                for(int i=0;i<=24;++i) {double a=i*2*pi/24;glVertex2d(b.l+8+7*std::cos(a),(b.b+b.t)/2+7*std::sin(a));}glEnd();
            }
            glColor3fv(white);glLineWidth(1);glBegin(GL_LINE_LOOP);
            for(int i=0;i<24;++i) {double a=i*2*pi/24;glVertex2d(b.l+8+7*std::cos(a),(b.b+b.t)/2+7*std::sin(a));}glEnd();
            text(b.l+24,(b.b+b.t)/2-6,c.label,colour,b.r-b.l-28,12);continue;
        }
        if(!frame.status_style||!c.selected) {
            rect(b.l,b.b,b.r,b.t,frame.status_style?white:edge);
            const bool map_button=views[id].panel==Panel::map_data&&(c.action==UiAction::add_cross||c.action==UiAction::add_flag||c.action==UiAction::landing_shift||c.action==UiAction::feature_center);
            rect(b.l+1,b.b+1,b.r-1,b.t-1,frame.status_style?(c.action==UiAction::close||map_button?status_bg:fill):c.selected?selected:fill);
        } else {
            // Every selected item owns an opaque fill; the airport tab is
            // above the bottom status strip and otherwise exposes the map.
            rect(b.l,b.b,b.r,b.t,status_bg);
        }
        const auto newline=c.label.find('\n');
        if(newline!=std::string::npos) {
            const std::string rows[]={c.label.substr(0,newline),c.label.substr(newline+1)};
            for(int row=0;row<2;++row) {
                const double width=map_text_width(rows[row],12);
                text(b.l+std::max(4.0,(b.r-b.l-width)/2),(b.b+b.t)/2+1-row*14,rows[row],c.enabled?white:dim,b.r-b.l-8,12);
            }
            continue;
        }
        double cap=frame.status_style?(c.action==UiAction::close?14:12):c.label.size()>20?14:16;
        double width=map_text_width(c.label,cap),x=b.l+std::max(5.0,(b.r-b.l-width)*.5);
        const bool selector=c.action==UiAction::focus||c.action==UiAction::airport_list||c.action==UiAction::initial_list||c.action==UiAction::initial_select||c.action==UiAction::result;
        selector_text(c,x,(b.b+b.t)/2-cap*.5,b.r-x-5,cap,selector&&views[id].panel==Panel::airport?green:c.selected?cyan:white);
        if(c.selected&&!frame.status_style)rect(b.l+1,b.t-2,b.r-1,b.t-1,cyan);
    }
}
void draw_compass(int id) {
    OANS_TRACE_SCOPE();
    const auto m=transform(id);int mode=id<2?nd_mode(id):4;
    const bool arc=mode==3,plan=mode==4;double radius=m.radius;
    const float ring[]={.90f,.90f,.90f};
    auto point=[&](double a,double r){a*=pi/180;return m.anchor+Vec2{r*std::sin(a),r*std::cos(a)};};
    auto curve=[&](double r,bool dashed){double low=arc?-62:0,high=arc?62:360;
        for(double a=low;a<high;a+=2)if(!dashed||int((a-low)/2)%3!=2)line(point(a,r),point(std::min(a+2,high),r),ring,1);};
    curve(radius,false);curve(radius*.5,true);
    auto caption=[&](Vec2 p,const std::string& s,double rotation,double cap){
        glMatrixMode(GL_MODELVIEW);glPushMatrix();glTranslated(p.x,p.y,0);glRotated(rotation,0,0,1);
        text(-map_text_width(s,cap)*.5,-cap*.5,s,white,70,cap);glPopMatrix();};
    if(plan) {
        const char* cardinal[]={"N","E","S","W"};for(int k=0;k<4;++k)caption(point(k*90,radius-18),cardinal[k],0,20);
    } else {
        double heading=value("magpsi"),start=arc?std::ceil((heading-60)/5)*5:0,stop=arc?heading+60:355;
        for(double degree=start;degree<=stop;degree+=5) {
            double a=degree-heading;if(!arc)a=std::remainder(a,360.0);
            int d=(static_cast<int>(degree)%360+360)%360;bool major=d%10==0;
            line(point(a,radius),point(a,radius-(major?13:7)),ring,1.2f);
            if((arc&&major)||(!arc&&d%30==0))caption(point(a,radius+(arc?20:-25)),std::to_string(d/10),-a,d%30==0?21:16);
        }
        line(point(0,radius-15),point(0,radius+15),taxi_yellow,2);
    }
    std::ostringstream half;half<<views[id].range_nm*.5;
    for(int sign:{-1,1}) {auto p=point(sign*52,radius*.5+12);text(p.x-14,p.y,half.str(),cyan,65,16);}
}
std::string selected_runway(const Airport* source,int id) {
    if(!source)return {};
    // Match the map's selected endpoint, including manual selection without FMS.
    if(airport&&airport->icao==source->icao&&id>=0&&id<3) {
        const auto& view=views[id];
        if(view.feature_kind==0&&view.feature_selection>=0&&view.feature_selection<int(map_features[0].size()))
            return map_features[0][view.feature_selection].name;
    }
    const auto& p=fms_port.plan();
    if(!p.observed)return {};
    const bool ground=value("ground",0)>0||value("ground",1)>0||value("ground",2)>0;
    if(p.origin.airport==source->icao&&(ground||p.origin.airport!=p.destination.airport))return p.origin.runway;
    if(p.destination.airport==source->icao)return p.destination.runway;
    return {};
}
bool advisory_display_available(int side,bool pfd) {
    if(!enabled||!profile_ok||!aircraft_ok||!config.nd||displayed_advisories().empty())return false;
    return aircraft_backend->advisory_available(aircraft_data,side,pfd);
}
void draw_advisory(int id,bool pfd=false) {
    OANS_TRACE_SCOPE();
    if(!a350_ui||displayed_advisories().empty())return;
    const int mode=id<2?nd_mode(id):4;
    if(!map_font.upload(XPLMGenerateTextureNumbers,XPLMBindTexture2d))throw std::runtime_error("Advisory font upload failed");
    const auto& vertices=a350_ui->advisory(mode,pfd,displayed_advisories(),selected_runway(displayed_advisory_airport(),id),advisory_blink());
    XPLMSetGraphicsState(0,1,0,0,1,0,0);XPLMBindTexture2d(map_font.texture(),0);
    draw_a350_vertices(vertices,render_gain);graphics();
}
void draw_route_plan(int id,const MapProjection& projection,double top) {
    if(route_quads.empty()||airport_map_loading)return;
    static std::array<RouteClipper,3> clippers; // Persistent per-view storage; render thread only.
    auto& clipper=clippers.at(id);
    XPLMSetGraphicsState(0,0,0,0,1,0,0);
    glBlendFunc(GL_SRC_ALPHA,GL_ONE_MINUS_SRC_ALPHA);
    glColor4f(float(.10*render_gain),float(.55*render_gain),float(render_gain),.60f);
    for(const auto& quad:route_quads) {
        const auto& polygon=clipper.clip(quad,projection,top);
        if(polygon.size()<3)continue;
        glBegin(GL_TRIANGLE_FAN);for(auto p:polygon)glVertex2d(p.x,p.y);glEnd();
    }
    graphics();
}
void draw_map(int id,bool nd) {
    OANS_TRACE_SCOPE();
    const float bg[]={0,0,0},pave[]={.243f,.243f,.243f};
    rect(0,0,600,600,bg);
    auto m=transform(id);const auto& view=views[id];
    const int mode=id<2?nd_mode(id):4;
    const bool boeing_header=nd&&boeing_nd()&&nd_on[id]!=0;
    const double header_bottom=boeing_header?((ff767_nd()||nd_on[id]==2)&&mode!=4?526:540):552;
    if(config.test&&nd) {
        rect(5,5,595,595,pave);rect(10,10,590,590,bg);
        for(int i=0;i<=5;++i) {double p=20+i*112;line({p,20},{p,580},cyan);line({20,p},{580,p},cyan);}
        line({0,0},{600,600},amber);line({0,600},{600,0},amber);
        text(40,535,"TOLISS OANS ND / CLICK TEST",green);text(40,505,"CLICK 4 CORNERS AND CENTER",cyan);
        text(40,475,"MAP TOGGLE IN PLUGINS MENU");
    } else if(airport) {
        struct AspectMatrix {
            AspectMatrix(double aspect) {glPushMatrix();glTranslated(300,0,0);glScaled(1/aspect,1,1);glTranslated(-300,0,0);}
            ~AspectMatrix(){glPopMatrix();}
        } aspect_matrix(nd_aspect(id));
        if(!a350_map)throw std::runtime_error("A350 map engine is not loaded");
        if(!map_font.upload(XPLMGenerateTextureNumbers,XPLMBindTexture2d))
            throw std::runtime_error("A350 font atlas upload failed");
        A350View input;
        input.center=m.center;input.anchor=m.anchor;input.scale=m.scale;input.angle=m.angle;
        input.radius=m.radius;input.bottom=m.bottom;input.width=m.width;
        input.lat=value("lat");input.lon=value("lon");input.psi=value("psi");input.mag=value("magpsi");
        input.simple_stand_names=config.simple_stand_names;
        input.boeing_full_compass=nd&&boeing_nd()&&nd_on[id]!=0;
        input.detail_quality=config.detail_quality;
        input.position_valid=aircraft_position_ready(id<2?id:-1);
        if(config.adsb_in)input.traffic=traffic_targets;
        input.mode=id<2?nd_mode(id):4;input.range=view.range_nm;
        input.map_runway=selected_runway(airport.get(),id);
        input.crosses=view.crosses;input.flags=view.flags;
        if(displayed_advisory_airport()&&airport->icao==displayed_advisory_airport()->icao) {
            input.runway_ahead=displayed_advisories();input.alert_blink=advisory_blink();
        }
        const auto& plan=fms_port.plan();
        input.outside_plan=airport_outside_active_plan(plan,airport->icao);
        if(plan.observed) {
            const bool ground=value("ground",0)>0||value("ground",1)>0||value("ground",2)>0;
            if(airport->icao==plan.origin.airport&&(ground||airport->icao!=plan.destination.airport)) {
                input.fms_airport=plan.origin.airport;input.fms_runway=plan.origin.runway;
            } else if(airport->icao==plan.destination.airport) {
                input.fms_airport=plan.destination.airport;input.fms_runway=plan.destination.runway;
            }
        }
        const auto frame=XPLMGetCycleNumber();
        const bool interactive=captured_view==id||input_owner==id;
        const int slot=a350_map->display_slot(id,input,frame,interactive);
        const auto& vertices=a350_map->render_base(slot,input,XPLMGetElapsedTime(),interactive,frame);
        if(texture_maps[slot].lock()!=a350_map) {
            map_textures[slot].invalidate();map_label_textures[slot].invalidate();texture_maps[slot]=a350_map;
        }
        XPLMSetGraphicsState(0,1,0,0,1,0,0);XPLMBindTexture2d(map_font.texture(),0);
        if(nd_aspect(id)==1&&map_textures[slot].update(vertices,map_font.texture(),a350_map->cache_stats(slot).builds,XPLMGenerateTextureNumbers))
            map_textures[slot].draw(render_gain,XPLMBindTexture2d,a350_map->base_view(slot),input);
        else MapTexture::draw_fallback(vertices,render_gain,a350_map->base_view(slot),input);
        // Alert fill sits over surfaces but below the independently cached labels.
        const auto& fill=a350_map->render_alert_fill(input);
        XPLMSetGraphicsState(0,1,0,0,1,0,0);XPLMBindTexture2d(map_font.texture(),0);
        if(!fill.empty())draw_a350_vertices(fill,render_gain);
        const auto& labels=a350_map->base_labels(slot);
        if(nd_aspect(id)==1&&map_label_textures[slot].update(labels,map_font.texture(),a350_map->cache_stats(slot).builds,XPLMGenerateTextureNumbers,true))
            map_label_textures[slot].draw(render_gain,XPLMBindTexture2d,a350_map->base_view(slot),input);
        else {
            XPLMBindTexture2d(map_font.texture(),0);
            MapTexture::draw_fallback(labels,render_gain,a350_map->base_view(slot),input);
        }
        const auto& compass=a350_map->render_compass(input,slot);
        XPLMSetGraphicsState(0,1,0,0,1,0,0);
        XPLMBindTexture2d(map_font.texture(),0);draw_a350_vertices(compass,render_gain);
        if(!route_quads.empty()) {
            graphics();
            draw_route_plan(id,m,header_bottom);
            XPLMSetGraphicsState(0,1,0,0,1,0,0);
            XPLMBindTexture2d(map_font.texture(),0);
        }
        draw_a350_vertices(a350_map->render_aircraft(input,slot),render_gain);graphics();
    } else {
        const bool loading=airport_map_loading;
        const bool mk_loading=nd&&three_stage_nd()&&loading;
        if(!mk_loading) {
            const std::string message=loading?"PLEASE WAIT":"ARPT NAV NOT AVAIL";
            text(300-map_text_width(message,22)*.5,300,message,loading?white:amber,-1,22);
        }
    }
    if(nd&&boeing_nd()&&nd_on[id]!=0&&mode==3&&view.follow) {
        // Draw the Boeing heading line and half-range mark inside the ARC.
        line({300,m.anchor.y+18},{300,m.anchor.y+m.radius},white,1);
        const double marker=m.anchor.y+m.radius*.5;
        line({291,marker},{309,marker},white,1);
        std::ostringstream mid;mid<<view.range_nm*.5;
        const auto label=mid.str();
        text(285-map_text_width(label,10),marker-3,label,white,-1,10,false);
    }
    // Flight information and compact airport header follow the A350 hierarchy.
    rect(0,header_bottom,600,600,bg);
    const std::string airport_label=airport?((airport->icao_explicit?"":"IDENT ")+airport->icao+
        (airport->iata.empty()?"":"  "+airport->iata)):"----";
    const bool heading=view.orientation<0?(mode==2||mode==3):view.orientation==1;
    if(boeing_header) {
        const bool half=three_stage_nd()&&nd_on[id]==1;
        const double header_gain=render_gain;
        if(half)render_gain=std::min(1.0,render_gain*1.6);
        // 787 display reference: compact flight data on the left, a
        // centred mode and magnetic heading, and the airport identifier.
        // The reference's buttons are visual placeholders for now.
        const float button_edge[]={.65f,.65f,.65f},button_idle[]={.28f,.28f,.28f},button_active[]={0,.32f,0};
        auto placeholder=[&](double l,double r,const char* label,bool active) {
            const double bottom=half?568:562,top=half?598:593;
            rect(l,bottom,r,top,button_edge);rect(l+2,bottom+2,r-2,top-2,active?button_active:button_idle);
            const double size=half?10:(std::strcmp(label,"MENU")==0?10:14);
            const double baseline=half?579:(std::strcmp(label,"MENU")==0?577:571);
            text((l+r-map_text_width(label,size))*.5,baseline,label,white,r-l-6,size);
        };
        if(half) {
            placeholder(4,240,"MAP",mode!=4);placeholder(246,480,"PLAN",mode==4);
            placeholder(502,594,"MENU",false);
            // The reference has a small down arrow under MENU.
            line({541,574},{548,570},white,1);line({548,570},{555,574},white,1);
            text(8,551,"GS",white,40,10);
            text(42,551,std::to_string(static_cast<int>(value("speed")/kt+.5)),white,45,12);
        } else {
            if(three_stage_nd()) {
                placeholder(182,298,"MAP",mode!=4);placeholder(303,418,"PLAN",mode==4);
                placeholder(557,590,"MENU",false);
                line({570,569},{573.5,565},white,1);line({573.5,565},{577,569},white,1);
            } else text(260,572,mode==4?"PLAN OANS":"MAP OANS",green,105,14);
            text(1,544,"GS",white,35,13);
            text(1,529,std::to_string(static_cast<int>(value("speed")/kt+.5)),white,46,13);
            text(36,544,"TAS",white,35,13);
            text(36,529,std::to_string(static_cast<int>(value("tas")/kt+.5)),white,38,13);
        }
        auto outline=[&](double l,double b,double r,double t) {
            rect(l,b,r,b+1,white);rect(l,t-1,r,t,white);rect(l,b,l+1,t,white);rect(r-1,b,r,t,white);
        };
        auto centered=[&](double l,double r,double y,const std::string& s,double size) {
            text((l+r-map_text_width(s,size))*.5,y,s,white,-1,size,false);
        };
        std::ostringstream range;range<<view.range_nm;
        if(half) {
            // Native split ND reference: the range box sits just below the
            // aircraft button strip, with two centred, compact text rows.
            rect(157,524,216,526,white);rect(157,555,216,557,white);
            rect(157,524,159,557,white);rect(214,524,216,557,white);
            centered(157,216,545,"RANGE",7.5);
            centered(157,216,528,range.str(),13.5);
        } else {
            rect(74,529,104,557,bg);
            outline(74,529,104,557);
            centered(74,104,545,"RANGE",7);
            centered(74,104,532,range.str(),11);
        }
        if(heading) {
            // Below 3 kt, ground track is unstable or undefined; show heading.
            // At 3 kt and above, show magnetic ground track when available.
            const bool has_track=dr("speed").numeric(0)&&std::isfinite(value("speed"))&&value("speed")>=3*kt&&
                dr("track_true").numeric(0)&&std::isfinite(value("track_true"));
            const double direction=has_track?value("track_true")+value("magpsi")-value("psi"):value("magpsi");
            int h=(static_cast<int>(std::lround(direction))%360+360)%360;
            std::ostringstream hdg;hdg<<std::setw(3)<<std::setfill('0')<<h;
            if(half) {
                const double left=300-map_text_width(hdg.str(),15)*.5-4;
                const double right=300+map_text_width(hdg.str(),15)*.5+4;
                const std::string source=has_track?"TRK":"HDG";
                text(left-map_text_width(source,10)-4,518,source,green,-1,10,false);
                // The native track indication has an open top and a
                // downward pointer, rather than a closed rectangular box.
                rect(left,513,right,515,white);
                rect(left,513,left+2,536,white);rect(right-2,513,right,536,white);
                line({296,513},{300,505},white,1.5);line({300,505},{304,513},white,1.5);
                centered(left,right,518,hdg.str(),15);
                text(right+4,518,"MAG",green,-1,10,false);
            } else {
                const std::string source=has_track?"TRK":"HDG";
                text(278-map_text_width(source,13),538,source,green,-1,13,false);
                rect(282,531,318,533,white);rect(282,531,284,558,white);rect(316,531,318,558,white);
                centered(282,318,538,hdg.str(),17);
                text(320,538,"MAG",green,36,13);
            }
        } else if(!half) {
            text(291,538,"N",green,20,17);
            line({306,539},{306,553},green,1.5);
            line({302,549},{306,553},green,1.5);line({306,553},{310,549},green,1.5);
        }
        else text(270,547,"NORTH UP",white,100,13);
        // During loading, show the requested airport rather than the previous
        // airport which may still be displayed while the new data is prepared.
        const bool loading=airport_map_loading.load();
        const std::string ident=loading&&!last_requested.empty()?last_requested:
            (airport?airport->icao:"----");
        if(half) {
            // Mirror the RANGE box about the heading centreline at x=300.
            rect(384,524,443,526,white);rect(384,555,443,557,white);
            rect(384,524,386,557,white);rect(441,524,443,557,white);
            if(loading) {
                centered(384,443,544,ident,8.5);
                centered(384,443,529,"LOAD",8.5);
            } else centered(384,443,544,ident,10);
        } else {
            rect(359,527,390,554,bg);
            outline(359,527,390,554);
            if(loading) {centered(359,390,542,ident,10);centered(359,390,531,"LOAD",10);}
            else centered(359,390,542,ident,10);
        }
        render_gain=header_gain;
    } else {
        text(8,578,"GS",white,40,16);text(47,576,std::to_string(static_cast<int>(value("speed")/kt+.5)),green,65,22);
        text(110,578,"TAS",white,60,16);text(165,578,value("tas")/kt>=100?std::to_string(static_cast<int>(value("tas")/kt+.5)):"---",green,70,16);
        std::string title=airport?airport->name:"NO AIRPORT";for(char& c:title)c=static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        double title_width=std::min(290.0,map_text_width(title,16));text(592-title_width,579,title,white,290,16);
        text(592-map_text_width(airport_label,18),554,airport_label,white,220,18);
        text(8,554,heading?"HDG UP":"NORTH UP",white,170,15);
    }
    if(advisory_test.active)text(125,44+status_bar_height(),"TEST",magenta,80,16);
    // Clear the strip before controls so its relocated arrow stays visible.
    if(status_bar_height()>0)rect(0,0,600,status_bar_height(),bg);
    if(!(config.test&&nd))draw_controls(id);
    if(nd&&three_stage_nd()&&nd_on[id]==2&&mode==4&&view.panel==Panel::closed) {
        const float edge[]={.65f,.65f,.65f},idle[]={.28f,.28f,.28f},active[]={0,.32f,0};
        const double y=status_bar_height();
        text(239,y+38,"MAP CENTERING",white,130,10);
        struct Button {double l,r;const char* label;bool selected;};
        const Button buttons[]={{180,236,"AIRPLANE",view.follow},{238,294,"DEST",false},
            {296,352,"CURSOR",!view.follow},{354,414,"CTR ON",false},{426,470,"PICK",false}};
        for(const auto& b:buttons) {
            rect(b.l,y+4,b.r,y+32,edge);rect(b.l+1,y+5,b.r-1,y+31,b.selected?active:idle);
            const bool pick=b.l==426;
            text((b.l+b.r-map_text_width(b.label,9))*.5,y+(pick?19:14),b.label,white,b.r-b.l-4,9);
            if(pick)text((b.l+b.r-map_text_width("WPT",9))*.5,y+8,"WPT",white,b.r-b.l-4,9);
        }
    }
    if(a350_ui&&mode==4&&airport&&!(config.test&&nd)&&airport_outside_active_plan(fms_port.plan(),airport->icao)) {
        const auto& notice=a350_ui->plan_notice(mode,true);
        XPLMSetGraphicsState(0,1,0,0,1,0,0);XPLMBindTexture2d(map_font.texture(),0);
        draw_a350_vertices(notice,render_gain);graphics();
    }
    if(status_bar_height()>0) {
        const float yellow[]={1,1,0};
        if(!airport_map_loading&&aircraft_position_ready(id<2?id:-1)&&!current_surface.empty()) {
            const double width=map_text_width(current_surface,16);
            rect(300-width*.5-5,stus_bar_safe_bottom,300+width*.5+5,status_bar_height()-1,yellow);
            rect(300-width*.5-3,stus_bar_safe_bottom+2,300+width*.5+3,status_bar_height()-3,bg);
            text(300-width*.5,13,current_surface,yellow,width,16,false);
        }
    }
}
// Convert the current virtual map rectangle to framebuffer scissor coordinates.
void scissor_map(double top=600) {
    GLdouble model[16],proj[16],x[2],y[2],z;GLint viewport[4],previous[4];
    glGetDoublev(GL_MODELVIEW_MATRIX,model);glGetDoublev(GL_PROJECTION_MATRIX,proj);glGetIntegerv(GL_VIEWPORT,viewport);
    gluProject(0,0,0,model,proj,viewport,&x[0],&y[0],&z);gluProject(600,top,0,model,proj,viewport,&x[1],&y[1],&z);
    int l=static_cast<int>(std::floor(std::min(x[0],x[1]))),b=static_cast<int>(std::floor(std::min(y[0],y[1])));
    int r=static_cast<int>(std::ceil(std::max(x[0],x[1]))),t=static_cast<int>(std::ceil(std::max(y[0],y[1])));
    if(glIsEnabled(GL_SCISSOR_TEST)) {glGetIntegerv(GL_SCISSOR_BOX,previous);l=std::max(l,previous[0]);b=std::max(b,previous[1]);r=std::min(r,previous[0]+previous[2]);t=std::min(t,previous[1]+previous[3]);}
    glEnable(GL_SCISSOR_TEST);glScissor(l,b,std::max(0,r-l),std::max(0,t-b));
}
void probe_nd(int id) {
    if(!panel_probe_requested||!dr("fbo").numeric())return;
    panel_probe_requested=false;
    using BindFramebuffer=void (APIENTRY*)(GLenum,GLuint);
    using BindBuffer=void (APIENTRY*)(GLenum,GLuint);
    auto bind_fbo=gl_proc<BindFramebuffer>("glBindFramebuffer");auto bind_buffer=gl_proc<BindBuffer>("glBindBuffer");
    if(!bind_fbo||!bind_buffer) {log("ND PROBE unavailable: framebuffer APIs missing");return;}
    GLdouble model[16],projection[16],x,y,z;GLint viewport[4],previous_read=0,pack=0,origin=0;
    glGetDoublev(GL_MODELVIEW_MATRIX,model);glGetDoublev(GL_PROJECTION_MATRIX,projection);glGetIntegerv(GL_VIEWPORT,viewport);
    if(!gluProject(300,300,0,model,projection,viewport,&x,&y,&z))return;
    if(gl_proc<void(APIENTRY*)(GLenum,GLenum)>("glClipControl"))glGetIntegerv(0x935C,&origin);
    glGetIntegerv(0x8CAA,&previous_read);glGetIntegerv(0x88ED,&pack);
    const auto target=static_cast<GLuint>(value("fbo"));
    // Only the SDK-provided active target is read, within this draw callback.
    // Preserve the caller's read target and pixel pack binding.
    if(static_cast<GLuint>(previous_read)!=target)bind_fbo(0x8CA8,target);
    if(pack)bind_buffer(0x88EB,0);
    unsigned char before[4]={},after[4]={},flipped[4]={};
    int ix=std::clamp(static_cast<int>(x),viewport[0],viewport[0]+viewport[2]-1);
    int iy=std::clamp(static_cast<int>(y),viewport[1],viewport[1]+viewport[3]-1);
    int flipped_y=2*viewport[1]+viewport[3]-iy-1;
    glReadPixels(ix,iy,1,1,GL_RGBA,GL_UNSIGNED_BYTE,before);
    glPushAttrib(GL_SCISSOR_BIT);glDisable(GL_SCISSOR_TEST);
    const float marker[]={1,0,1};rect(292,292,308,308,marker);glPopAttrib();
    glReadPixels(ix,iy,1,1,GL_RGBA,GL_UNSIGNED_BYTE,after);
    glReadPixels(ix,flipped_y,1,1,GL_RGBA,GL_UNSIGNED_BYTE,flipped);
    auto error=glGetError();
    if(pack)bind_buffer(0x88EB,static_cast<GLuint>(pack));
    if(static_cast<GLuint>(previous_read)!=target)bind_fbo(0x8CA8,static_cast<GLuint>(previous_read));
    std::ostringstream s;s<<"ND PROBE side="<<id<<" fbo="<<target<<" read_before="<<previous_read<<" pack="<<pack
        <<" reverse_y="<<value("reverseY")<<" clip_origin="<<origin<<" xy="<<ix<<','<<iy
        <<" rgb_before="<<int(before[0])<<','<<int(before[1])<<','<<int(before[2])
        <<" rgb_after="<<int(after[0])<<','<<int(after[1])<<','<<int(after[2])
        <<" rgb_flipped="<<int(flipped[0])<<','<<int(flipped[1])<<','<<int(flipped[2])<<" gl_error="<<error;log(s.str());
}
void clear_nd_rect(double l,double b,double width,double height) {
    const float black[3]={0,0,0};
    rect(l,b,l+width,b+height,black);
}
void render_rect(double l,double b,double width,double height,int id,bool nd) {
    OANS_TRACE_SCOPE();
    GLint matrix_mode;glGetIntegerv(GL_MATRIX_MODE,&matrix_mode);glMatrixMode(GL_MODELVIEW);glPushMatrix();
    glTranslated(l,b,0);glScaled(width/600,height/600,1);
    render_aspect=nd?nd_aspect(id):1;
    glPushAttrib(GL_SCISSOR_BIT|GL_LINE_BIT|GL_CURRENT_BIT);
    scissor_map(nd&&three_stage_nd()&&nd_on[id]==1?magknight::display::half_overlay_top:600);
    // Calibration geometry is bounded by the ND itself; omit our computed
    // scissor during this diagnostic to distinguish clipping from late redraw.
    if(nd&&config.test)glDisable(GL_SCISSOR_TEST);
    map_text=true;
    if(!nd||nd_on[id])draw_map(id,nd);
    if(nd&&a350_ui&&oans_switch_visible(id)) {
        if(!map_font.upload(XPLMGenerateTextureNumbers,XPLMBindTexture2d))
            throw std::runtime_error("A350 checkbox font atlas upload failed");
        XPLMSetGraphicsState(0,1,0,0,1,0,0);XPLMBindTexture2d(map_font.texture(),0);
        glPushMatrix();glTranslated(oans_horizontal_offset,-oans_vertical_offset+oans_aircraft_y_shift(id),0);
        glTranslated(oans_base_box.r,0,0);glScaled(1/render_aspect,1,1);glTranslated(-oans_base_box.r,0,0);
        draw_a350_vertices(a350_ui->oans_switch(nd_on[id]!=0).vertices,render_gain);
        glPopMatrix();graphics();
    }
    if(!nd||advisory_display_available(id,false))draw_advisory(id);
    if(a350_ui&&(!nd||nd_on[id]))if(auto at=pointer_on_map(id)) {
        const auto& vertices=a350_ui->cursor(*at,config.cursor_style%2!=0,config.cursor_style>=2);
        XPLMSetGraphicsState(0,1,0,0,1,0,0);XPLMBindTexture2d(map_font.texture(),0);
        glPushMatrix();glTranslated(at->x,0,0);glScaled(1/render_aspect,1,1);glTranslated(-at->x,0,0);
        draw_a350_vertices(vertices,render_gain);glPopMatrix();graphics();
    }
    map_text=false;render_aspect=1;if(nd&&nd_on[id]&&config.test)probe_nd(id);glPopAttrib();
    OANS_TRACE("render_rect OpenGL submission done side="+std::to_string(id));
    glMatrixMode(GL_MODELVIEW);glPopMatrix();glMatrixMode(matrix_mode);
}
void render_advisory_rect(double l,double b,double width,double height,int side,bool pfd) {
    OANS_TRACE_SCOPE();
    GLint mode;glGetIntegerv(GL_MATRIX_MODE,&mode);glMatrixMode(GL_MODELVIEW);glPushMatrix();
    glTranslated(l,b,0);glScaled(width/600,height/600,1);
    glPushAttrib(GL_SCISSOR_BIT|GL_LINE_BIT|GL_CURRENT_BIT);scissor_map();
    draw_advisory(side,pfd);glPopAttrib();glMatrixMode(GL_MODELVIEW);glPopMatrix();glMatrixMode(mode);
}
const char* nd_overlay_blocked(int side,bool ignore_range) {
    if(!enabled)return "PLUGIN DISABLED";
    if(!aircraft_ok||!profile_ok)return "AIRCRAFT PROFILE UNAVAILABLE";
    if(!config.nd)return "ND DISABLED IN CONFIG";
    // Use the OANS projection for mode gating when it has its own ARC view.
    // Power, brightness, physical range and display-switch gates stay with the aircraft.
    const aircraft::DataAccess overlay_data{
        [side](const std::string& key,int index,double fallback) {
            if(oans_arc[side]&&key=="mode"+std::to_string(side))return 3.0;
            return aircraft_data.value(key,index,fallback);
        },aircraft_data.numeric};
    // Magknight holds its shared selector at 1 during OANS. Its backend checks NM.
    if(!ignore_range&&!three_stage_nd()&&wheel_controls_native_range()&&aircraft_backend->range_selector) {
        const auto selector=aircraft_backend->range_selector(side);
        if(value(selector.key,0,-1)>0)return "SET MINIMUM PHYSICAL ND RANGE";
    }
    return aircraft_backend->overlay_blocked(overlay_data,side,config.test,ignore_range);
}
const char* nd_blocked(int side) {
    const char* blocked=nd_overlay_blocked(side);
    if(blocked[0])return blocked;
    return nd_on[side]?"":"SIDE MAP SWITCH OFF";
}
bool nd_available(int side) {return nd_blocked(side)[0]=='\0';}
bool nd_overlay_available(int side) {return nd_overlay_blocked(side)[0]=='\0';}
bool nd_wheel_available(int side) {
    return nd_overlay_blocked(side,wheel_controls_native_range()&&!config.test)[0]=='\0';
}
void log_display_state() {
#if OANS_DEBUG
    static double next=0,last_draw_at=0;
    static unsigned long long previous_passes=0;
    static std::string previous_health,previous_side[2];
    if(heartbeat<next&&next-heartbeat<=1)return;
    next=heartbeat+1;
    const auto passes=static_cast<unsigned long long>(pass_count[1])+pass_count[2];
    if(passes!=previous_passes) {previous_passes=passes;last_draw_at=heartbeat;}
    const std::string health=passes==0?"NO_GAUGE_CALLBACK_YET":
        heartbeat-last_draw_at>5?"NO_RECENT_GAUGE_CALLBACK":"GAUGE_CALLBACKS_ACTIVE";
    if(health!=previous_health) {
        previous_health=health;
        display_log("ND_DRAW health="+health+" passes="+std::to_string(passes)+" final_visibility=UNVERIFIED");
    }
    for(int side=0;side<2;++side) {
        const std::string blocked=nd_blocked(side);
        const std::string state="ND_DISPLAY side="+std::to_string(side)+
            " switch_visible="+std::to_string(nd_overlay_available(side)&&oans_switch_visible(side))+
            " checked="+std::to_string(nd_on[side])+" blocked="+(blocked.empty()?"NONE":blocked);
        if(state!=previous_side[side]) {previous_side[side]=state;display_log(state);}
    }
#endif
}
int gauge_draw(XPLMDrawingPhase,int,void*) {
    OANS_TRACE_SCOPE();
    try {
        const double now=XPLMGetElapsedTime();
        if(!enabled||now-heartbeat>1)return 1;
        const int rt=static_cast<int>(value("rt"));OANS_TRACE("Gauge panel_render_type="+std::to_string(rt)+" enabled="+std::to_string(enabled)+" profile="+std::to_string(profile_ok)+" aircraft="+std::to_string(aircraft_ok));if(rt>=0&&rt<=2)++pass_count[rt];
        if(rt!=2&&(rt!=1||ff767_nd()))return 1;
        auto& trace=panel_trace[rt];trace.time=now;
        bool overlay[2]={},nd_task[2]={},advisory_nd[2]={},advisory_pfd[2]={},draw_needed=false;
        for(int side=0;side<2;++side) {
            const char* blocked=nd_overlay_blocked(side);
            overlay[side]=blocked[0]=='\0';
            trace.blocked[side]=blocked[0]?blocked:(nd_on[side]?"":"SIDE MAP SWITCH OFF");
            // A native RANGE selector can leave an eligible ND with nothing to draw.
            nd_task[side]=overlay[side]&&(nd_on[side]||(rt==2&&a350_ui&&oans_switch_visible(side)));
            if(rt==2) {
                advisory_nd[side]=advisory_display_available(side,false);
                advisory_pfd[side]=advisory_display_available(side,true);
            }
            draw_needed=draw_needed||nd_task[side]||advisory_nd[side]||advisory_pfd[side];
        }
        if(!draw_needed)return 1; // No GL queries or state setup on the idle path.
        const bool sample=trace.sampled_at<0||now<trace.sampled_at||now-trace.sampled_at>=1||
            trace.sample_generation!=panel_trace_generation;
        // Capture the live transform once per callback, not once per side.
        GLdouble model[16],projection[16];GLint viewport[4];
        glGetDoublev(GL_MODELVIEW_MATRIX,model);glGetDoublev(GL_PROJECTION_MATRIX,projection);
        glGetIntegerv(GL_VIEWPORT,viewport);
        if(sample) {
            trace.sampled_at=now;trace.sample_generation=panel_trace_generation;
            std::fill(trace.target,trace.target+4,0.);
            for(auto& rect:trace.projected)std::fill(rect,rect+4,0.);
            std::copy(viewport,viewport+4,trace.viewport);
            trace.bounds[0]=value("pl");trace.bounds[1]=value("pb");
            trace.bounds[2]=value("pr")-trace.bounds[0];trace.bounds[3]=value("pt")-trace.bounds[1];
        }

#if OANS_DEBUG
        static bool gpu_logged=false;
        if(!gpu_logged) {
            gpu_logged=true;
            for(auto key:{GL_VENDOR,GL_RENDERER,GL_VERSION}) {
                OANS_TRACE("glGetString query="+std::to_string(key));const auto* text=glGetString(key);
                OANS_TRACE(std::string("OpenGL info=")+(text?reinterpret_cast<const char*>(text):"no current context"));
            }
        }
#endif
        if(sample) {
            glGetIntegerv(GL_POLYGON_MODE,trace.polygon);
            glGetIntegerv(0x8B8D,&trace.program);glGetIntegerv(0x85B5,&trace.vao);glGetIntegerv(0x8894,&trace.vbo);
            glGetIntegerv(0x8009,&trace.blend_equation);
            trace.cull=glIsEnabled(GL_CULL_FACE);trace.logic=glIsEnabled(GL_COLOR_LOGIC_OP);
            trace.stencil=glIsEnabled(GL_STENCIL_TEST);trace.scissor_on=glIsEnabled(GL_SCISSOR_TEST);
            glGetIntegerv(GL_SCISSOR_BOX,trace.scissor);
            OANS_TRACE("OpenGL sampled panel state viewport="+std::to_string(viewport[0])+","+std::to_string(viewport[1])+","+std::to_string(viewport[2])+","+std::to_string(viewport[3]));
        }
        // Panel preview confirms authored +V maps directly to these rows.
        // is_reverse_y describes 3-D drawing and can be stale in panel callbacks.
        auto target=texture_rectangle(model,projection,viewport);
        if(!target||viewport[2]<100||viewport[3]<100) {
            for(auto& reason:trace.blocked)if(reason.empty())reason="INVALID PANEL TEXTURE TRANSFORM";
            return 1;
        }
        // These 767 layouts were calibrated in the complete, wide panel atlas.
        if(ff767_nd()&&(viewport[2]<2000||viewport[3]<1000||
                        std::abs(double(viewport[2])/viewport[3]-2)>.05)) {
            for(int side=0;side<2;++side)if(nd_task[side])
                trace.blocked[side]="FF767 PANEL ATLAS SIZE MISMATCH";
            return 1;
        }
        const double l=target->l,b=target->b,w=target->w,h=target->h;
        if(sample) {
            trace.target[0]=l;trace.target[1]=b;trace.target[2]=l+w;trace.target[3]=b+h;
        }
        OANS_TRACE("OpenGL capture/setup begin");
        DrawingState drawing_state(graphics,restore_graphics);
        OANS_TRACE("OpenGL capture/setup done");
        for(int side=0;side<2;++side)if(nd_task[side]) {
            OANS_TRACE("ND geometry side="+std::to_string(side));
            const auto uv=nd_render_uv(side);
            if(sample) {
                GLdouble z;
                gluProject(l+uv[0]*w,b+uv[1]*h,0,model,projection,viewport,&trace.projected[side][0],&trace.projected[side][1],&z);
                gluProject(l+uv[2]*w,b+uv[3]*h,0,model,projection,viewport,&trace.projected[side][2],&trace.projected[side][3],&z);
            }
            if(rt==1) {if(nd_on[side])clear_nd_rect(l+uv[0]*w,b+uv[1]*h,(uv[2]-uv[0])*w,(uv[3]-uv[1])*h*(three_stage_nd()&&nd_on[side]==1?magknight::display::half_overlay_top/600:1));}
            else {
                render_gain=std::clamp(aircraft_backend->brightness(aircraft_data,side,false),0.0,1.0);
                render_rect(l+uv[0]*w,b+uv[1]*h,(uv[2]-uv[0])*w,(uv[3]-uv[1])*h,side,true);render_gain=1;
            }
            ++trace.submitted[side];
        }
        if(rt==2)for(int side=0;side<2;++side) {
            for(bool pfd:{false,true})if(pfd?advisory_pfd[side]:(advisory_nd[side]&&!nd_task[side])) {
                const auto& uv=aircraft_backend->uv(aircraft_data,side,pfd);
                render_gain=std::clamp(aircraft_backend->brightness(aircraft_data,side,pfd),0.0,1.0);
                render_advisory_rect(l+uv[0]*w,b+uv[1]*h,(uv[2]-uv[0])*w,(uv[3]-uv[1])*h,side,pfd);render_gain=1;
            }
        }
    } catch(const std::exception& e) {map_text=false;render_aspect=1;render_gain=1;config.nd=false;status="ND DRAW ERROR";log(e.what());display_log(std::string("ND_DRAW ERROR: ND rendering disabled for this session; ")+e.what());}
    return 1;
}
std::pair<UiAction,int> map_label(int id,Vec2 p) {
    if(!airport)return {UiAction::none,-1};
    // Map gestures are handled by OANS controls.
    auto m=transform(id);p=map_pointer(id,p);double best=35;int runway=-1;
    for(size_t i=0;i<airport->runways.size();++i) {double d=length(m.to(airport->runways[i].start)-p);if(d<best) {best=d;runway=static_cast<int>(i);}}
    return runway>=0?std::make_pair(UiAction::runway_next,runway):std::make_pair(UiAction::none,-1);
}
std::array<double,3> rotate_point(const double* p) {
    const double psi=value("psi")*pi/180,t=value("theta")*pi/180,f=value("phi")*pi/180;
    double x=p[0]*std::cos(f)+p[1]*std::sin(f),y=-p[0]*std::sin(f)+p[1]*std::cos(f);
    double y2=y*std::cos(t)-p[2]*std::sin(t),z2=y*std::sin(t)+p[2]*std::cos(t);
    return {value("lx")+x*std::cos(psi)-z2*std::sin(psi),value("ly")+y2,value("lz")+x*std::sin(psi)+z2*std::cos(psi)};
}
void update_click_projection() {
    OANS_TRACE_SCOPE();
    click_update_at=XPLMGetElapsedTime();
    click_inverse[0].reset();click_inverse[1].reset();
    for(auto& side:efis_inverse)for(auto& plane:side)plane.reset();
    click_camera_gap=-1;
    click_world_used={};click_acf_used={};click_projection_used={};
    click_window_size[0]=click_window_size[1]=0;
    click_screen_bounds[0]=click_screen_bounds[1]=click_screen_bounds[2]=click_screen_bounds[3]=0;
    if(value("view")!=1026||value("vr")!=0||!dr("acf").has(15)||!dr("projection").has(15))return;
    double m[16],a[16],p[16];
    for(int i=0;i<16;++i) {m[i]=value("world",i);a[i]=value("acf",i);p[i]=value("projection",i);}
    // Audited ND corners are already relative to the nominal aircraft CG.
    // X-Plane composes acf_matrix in double precision before exposing floats.
    // Going via world_matrix loses millimetres at distant local origins, which
    // become several screen pixels for a cockpit display close to the eye.
    // Read the aircraft and projection transforms together in this window draw.
    if(dr("hx").numeric()&&dr("hy").numeric()&&dr("hz").numeric()&&dr("hpsi").numeric()&&dr("htheta").numeric()) {
        double head[3]={value("hx"),value("hy"),value("hz")};auto eye=rotate_point(head);
        double camera[3]={-(m[0]*m[12]+m[1]*m[13]+m[2]*m[14]),-(m[4]*m[12]+m[5]*m[13]+m[6]*m[14]),-(m[8]*m[12]+m[9]*m[13]+m[10]*m[14])};
        click_camera_gap=std::sqrt(std::pow(camera[0]-eye[0],2)+std::pow(camera[1]-eye[1],2)+std::pow(camera[2]-eye[2],2));
    }
    double ww=value("ww"),wh=value("wh");int l,t,r,b;XPLMGetScreenBoundsGlobal(&l,&t,&r,&b);
    click_window_size[0]=ww;click_window_size[1]=wh;
    click_screen_bounds[0]=l;click_screen_bounds[1]=t;click_screen_bounds[2]=r;click_screen_bounds[3]=b;
    for(int i=0;i<16;++i) {click_world_used[i]=m[i];click_acf_used[i]=a[i];click_projection_used[i]=p[i];}
    for(double v:a)if(!std::isfinite(v))return;
    if(std::abs(a[15]-1)>1e-6)return;
    if(ww<100||wh<100||r<=l||t<=b||std::abs(p[15])>1e-6)return;
    // Require a single main viewport. Multi-monitor and VR need their own camera mapping.
    double sx=(r-l)/ww,sy=(t-b)/wh;if(std::abs(sx-sy)>.03)return;
    const auto project=[&](const std::array<double,3>& v,Vec2& out) {
        double e[4]={},c[4]={};
        for(int row=0;row<4;++row) {e[row]=a[12+row];for(int j=0;j<3;++j)e[row]+=a[j*4+row]*v[j];}
        for(int row=0;row<4;++row)for(int j=0;j<4;++j)c[row]+=p[j*4+row]*e[j];
        if(!(c[3]>.001))return false;
        out={l+(c[0]/c[3]*.5+.5)*(r-l),b+(c[1]/c[3]*.5+.5)*(t-b)};
        return std::isfinite(out.x)&&std::isfinite(out.y);
    };
    // Project the skirt and grip separately. A330_cockpit has no attachment
    // offset. Convert its 162 degree local X rotation to the panel normal.
    if(zoom_profile.projected_wheel())for(int side=0;side<2;++side)for(int plane=0;plane<2;++plane) {
        const double angle=72.000168*3.141592653589793/180;
        const double x=zoom_profile.a330_geometry?(side?.15654:-.15654):(side?.16472:-.16562);
        const double base_y=zoom_profile.a330_geometry?.84378+3.28*.3048:4.4*.3048+.34601;
        const double base_z=zoom_profile.a330_geometry?1.90321-zoom_profile.cg_z_ft*.3048:-33.25*.3048-4.40508;
        const double depth=(zoom_profile.a330_geometry?0:.00569)+(plane?.01325:.0023);
        const double radius=plane?.009:.012;
        std::array<Vec2,4> q;
        bool valid=true;
        for(int k=0;k<4;++k) {
            const double z=(zoom_profile.a330_geometry?0:-.03878)+(k<2?-radius:radius);
            valid=valid&&project({x+((k==0||k==3)?-radius:radius),
                base_y+depth*std::cos(angle)-z*std::sin(angle),
                base_z+depth*std::sin(angle)+z*std::cos(angle)},q[k]);
        }
        if(valid)if(auto hom=Homography::quad(q))efis_inverse[side][plane]=hom->inverse();
    }
    for(int side=0;side<2;++side)if(nd_wheel_available(side)) {
        std::array<Vec2,4> q;bool valid=true;
        for(int k=0;k<4;++k) {
            const auto full=nd_corners(side);
            const auto v=three_stage_nd()?magknight::display::corner(full,k,nd_on[side],nd_half_right(side)):
                std::array<double,3>{full[k][0],full[k][1],full[k][2]};
            if(!project(v,q[k])) {valid=false;break;}
        }
        if(valid) {click_quad[side]=q;auto hom=Homography::quad(q);if(hom)click_inverse[side]=hom->inverse();}
    }
}
void overlay_draw(XPLMWindowID,void*) {
    OANS_TRACE_SCOPE();update_click_projection();}
bool nd_point(int id,int x,int y,Vec2& out,bool outside=false,bool wheel=false) {
    if(!click_inverse[id]||!(wheel?nd_wheel_available(id):nd_overlay_available(id)))return false;
    auto p=click_inverse[id]->map({static_cast<double>(x),static_cast<double>(y)});
    if(!std::isfinite(p.x)||!std::isfinite(p.y))return false;
    out={p.x*600,(1-p.y)*600};
    return outside||(p.x>=0&&p.x<=1&&p.y>=0&&p.y<=1);
}
void pointer(int id,Vec2 p,Vec2 pixels,XPLMMouseStatus action,bool allow_actions=true) {
    OANS_TRACE_SCOPE();
    auto& s=views[id];auto& g=gestures[id];
    if(id<2) {
        const bool switch_visible=oans_switch_visible(id);
        if(allow_actions&&switch_visible&&action==xplm_MouseDown&&oans_hit_box(id).contains(p)) {
            g.begin(p,pixels,false);captured_view=id;return;
        }
        if(allow_actions&&switch_visible&&g.pressed&&oans_hit_box(id).contains(g.down)) {
            g.move(pixels);
            if(action==xplm_MouseUp) {
                const bool toggle=!g.moved&&oans_hit_box(id).contains(p);
                release_input();
                if(toggle) {
                    toggle_nd(id);
                    s.menu=false;
                    status=nd_on[id]?"OANS MAP ON":"OANS MAP OFF";
                }
            }
            return;
        }
        if(!nd_available(id))return;
    }
    if(action==xplm_MouseDown) {
        if(id<2&&three_stage_nd()&&nd_on[id]==2&&nd_mode(id)==4&&s.panel==Panel::closed&&
           p.y>=status_bar_height()+4&&p.y<status_bar_height()+32&&p.x>=180&&p.x<470) {
            if(allow_actions&&p.x<236)s.follow=true;
            return; // remaining full-PLAN buttons are visual placeholders
        }
        // Placeholder buttons must not fall through to the header's existing
        // orientation shortcut while their real actions are unimplemented.
        if(id<2&&three_stage_nd()&&nd_on[id]!=0&&p.y>=568&&p.y<598&&
           (nd_on[id]==1||((p.x>=185&&p.x<420)||(p.x>=548&&p.x<594))))return;
        auto frame=nd_controls(s,ui_model(s.panel));
        filter_aircraft_controls(id,frame);
        const auto* hit=frame.hit(p);
        if(p.y<status_bar_height()&&(!allow_actions||!hit||hit->action!=UiAction::panel_toggle&&hit->action!=UiAction::zoom_in&&hit->action!=UiAction::zoom_out))return;
        const bool map_area=p.y>=transform(id).bottom&&p.y<550&&(!s.menu||!allow_actions)&&!frame.hit(p)
            &&!(id<2&&oans_switch_visible(id)&&oans_hit_box(id).contains(p))&&(!allow_actions||map_label(id,p).first==UiAction::none);
        g.begin(p,pixels,map_area);captured_view=id;return;
    }
    if(!g.pressed)return;
    if(g.move(pixels)) {
        auto m=transform(id);s.center=m.center+(m.from(map_pointer(id,g.last))-m.from(map_pointer(id,p)));s.follow=false;g.last=p;
    }
    if(action!=xplm_MouseUp)return;
    const bool moved=g.moved;const Vec2 down=g.down;g.clear();captured_view=-1;
    if(moved||!allow_actions)return;
    auto frame=nd_controls(s,ui_model(s.panel));
    filter_aircraft_controls(id,frame);
    const auto* before=frame.hit(down);const auto* after=frame.hit(p);
    if(before) {
        if(after&&before->action==after->action&&before->argument==after->argument&&after->enabled)ui_action(id,after->action,after->argument);
        return;
    }
    if(s.menu) {s.menu=false;return;}
    if(s.panel!=Panel::closed)return; // panel background never selects a map label underneath
    if(p.y>=550) {ui_action(id,UiAction::orient);return;}
    if(p.y<55)return;
    const auto label=map_label(id,p);
    if(label.first==UiAction::runway_next) {
        select_runway(label.second);s.feature_kind=0;s.feature_selection=label.second;
    }
    else {if(input_owner>=0)release_input();show_context(s,p,transform(id).from(map_pointer(id,p)));}
}
int overlay_click(XPLMWindowID,int x,int y,XPLMMouseStatus action,void*) {
    OANS_TRACE_SCOPE();OANS_TRACE("Mouse x="+std::to_string(x)+" y="+std::to_string(y)+" action="+std::to_string(action));
    if(captured_view>=0&&captured_view<2&&action!=xplm_MouseDown) {
        Vec2 p;const int id=captured_view;
        if(nd_point(id,x,y,p,true))pointer(id,p,{double(x),double(y)},action);
        else release_input();
        return 1;
    }
    for(int side=0;side<2;++side) {Vec2 p;if(!nd_point(side,x,y,p))continue;
        const bool switch_hit=oans_switch_visible(side)&&oans_hit_box(side).contains(p);
        if(!nd_on[side]&&!switch_hit)continue;
        if(config.test&&!switch_hit) {
            if(action==xplm_MouseDown) {++hit_count[side];std::ostringstream s;s<<"ND "<<side<<" click normalized="<<p.x/600<<','<<1-p.y/600;status=s.str();log(status);}
        } else {
            if(action==xplm_MouseDown)++hit_count[side];
            pointer(side,p,{double(x),double(y)},action);
        }
        return 1;
    }
    if(action==xplm_MouseDown&&input_owner>=0&&input_owner<2)release_input();
    return 0;
}
// The Falcon display cannot pan. Let X-Plane start camera drags even
// when the initial right-button press lands inside the map hitbox.
bool pass_right_to_camera() {
    return aircraft_backend&&std::strcmp(aircraft_backend->id,"falcon8x")==0;
}
int overlay_right(XPLMWindowID,int x,int y,XPLMMouseStatus action,void*) {
    if(pass_right_to_camera())return 0;
    OANS_TRACE_SCOPE();OANS_TRACE("Mouse x="+std::to_string(x)+" y="+std::to_string(y)+" action="+std::to_string(action));
    if(captured_view>=0&&captured_view<2&&action!=xplm_MouseDown) {
        Vec2 p;const int id=captured_view;
        if(nd_point(id,x,y,p,true))pointer(id,p,{double(x),double(y)},action,false);
        else if(action==xplm_MouseUp) {gestures[id].clear();captured_view=-1;}
        return 1;
    }
    for(int id=0;id<2;++id) {Vec2 p;if(!nd_available(id)||!nd_point(id,x,y,p))continue;
        if(!config.test)pointer(id,p,{double(x),double(y)},action,false);
        return 1;
    }
    return 0;
}
void ui_key(XPLMWindowID w,char key,XPLMKeyFlags flags,char,void*,int losing) {
    OANS_TRACE_SCOPE();
    if(losing) {if(input_owner>=0)views[input_owner].editing=false;input_owner=-1;return;}
    if(!enabled) {if(input_owner>=0)release_input();return;}
    const int id=input_owner;
    if(id<0||!views[id].editing||views[id].panel!=Panel::airport||!(flags&xplm_DownFlag))return;
    if((id==2&&w!=window)||(id<2&&w!=mouse_window))return;
    if(key==13)display_airport(id);
    else if(key==8)ui_action(id,UiAction::backspace);
    else if(key==27) {release_input();views[id].panel=Panel::closed;}
    else if(std::isalnum(static_cast<unsigned char>(key))||key==' ')ui_action(id,UiAction::character,key);
}
XPLMCursorStatus cursor_noop(XPLMWindowID,int,int,void*) {return xplm_CursorDefault;}
void close_oans_from_wheel(int side);
bool scroll_native_nd_range(int side,int clicks) {
    if(!aircraft_backend->range_selector)return false;
    const auto selector=aircraft_backend->range_selector(side);
    const auto& ref=dr(selector.key);
    const double current=ref.get(0,-1);
    if(!std::isfinite(current)||current<0||current>selector.last_detent||std::floor(current)!=current)return false;
    const int start=static_cast<int>(current);
    const int target=std::clamp(start-std::clamp(clicks,-10,10),0,selector.last_detent);
    if(target==start)return true;
    const char* name=clicks>0?selector.zoom_in_command:selector.zoom_out_command;
    if(const auto command=name?XPLMFindCommand(name):nullptr) {
        for(int step=0;step<std::abs(start-target);++step)XPLMCommandOnce(command);
        return true;
    }
    if(!ref.set_detent(target))return false;
    if(three_stage_nd()&&target>1&&mk_range_control.active) {
        // A shared ND range change must not be consumed as an OANS zoom on the next frame.
        mk_range_control.reset();
        for(int id=0;id<2;++id)if(nd_on[id])close_oans_from_wheel(id);
    }
    return true;
}
void close_oans_from_wheel(int side) {
    if(input_owner==side||captured_view==side)release_input();
    nd_on[side]=0;
    oans_arc[side]=false;
    views[side].menu=false;
    status="OANS MAP OFF";
}
namespace efis {
int sides[]={0,1};
XPLMDataRef refs[3]{};
bool active() {
    if(!enabled||!efis_available()||!aircraft_ok||!profile_ok||config.test||
       !refs[0]||!refs[1]||!refs[2])return false;
    for(int side=0;side<2;++side) {
        const auto& r=dr(aircraft_backend->range_selector(side).key);
        if(!r.writable||!(r.type&(xplmType_Int|xplmType_Float|xplmType_Double)))return false;
    }
    return true;
}
float ready(void*) {return active()?1.f:0.f;}
float read_range(void* context) {
    if(!active())return 0;
    const int side=*static_cast<int*>(context);
    const double native=value(aircraft_backend->range_selector(side).key,0,0);
    if(native!=0||!nd_on[side])return static_cast<float>(native);
    return -1.f-static_cast<float>(zoom_index(views[side]));
}
void write_range(void* context,float requested) {
    if(!active()||!std::isfinite(requested))return;
    const int side=*static_cast<int*>(context);
    const int step=static_cast<int>(std::round(std::clamp(requested,-5.f,5.f)));
    const auto& native=dr(aircraft_backend->range_selector(side).key);
    const int target=std::max(0,step);
    if(native.get(0,-1)!=target&&!native.set_detent(target))return;
    if(step>=0) {
        if(nd_on[side])close_oans_from_wheel(side);
        return;
    }
    if(!nd_on[side])toggle_nd(side);
    auto& view=views[side];
    reset_zoom(view);
    for(int i=-1;i>step;--i)zoom(view,true);
}
void install() {
    const char* names[]={"calibra/efis/range_capt","calibra/efis/range_fo","calibra/efis/ready"};
    for(int i=0;i<3;++i) {
        void* context=i<2?&sides[i]:nullptr;
        refs[i]=XPLMRegisterDataAccessor(names[i],xplmType_Float,i<2,nullptr,nullptr,
            i<2?read_range:ready,i<2?write_range:nullptr,nullptr,nullptr,nullptr,nullptr,
            nullptr,nullptr,nullptr,nullptr,context,context);
        if(!refs[i])log(std::string("EFIS registration failed: ")+names[i]);
    }
}
void uninstall() {
    for(auto& ref:refs)if(ref){XPLMUnregisterDataAccessor(ref);ref=nullptr;}
}
}
int overlay_wheel(XPLMWindowID,int x,int y,int wheel,int clicks,void*) {
    OANS_TRACE_SCOPE();
    if(wheel!=0||clicks==0)return 0;
    if(zoom_profile.projected_wheel()&&efis::active())for(int side=0;side<2;++side) {
        for(const auto& inverse:efis_inverse[side])if(inverse) {
            const auto uv=inverse->map({double(x),double(y)});
            if(!(std::hypot(uv.x-.5,uv.y-.5)<=.5))continue;
            // Native zero represents both 10 NM and every OANS scale.
            // Consume one detent before the stock manipulator sees the event.
            auto* context=&efis::sides[side];
            const float current=efis::read_range(context);
            efis::write_range(context,current+(clicks>0?1.f:-1.f));
            return 1;
        }
    }
    for(int id=0;id<2;++id) {
        Vec2 p;
        if(!nd_point(id,x,y,p,false,true)||(oans_switch_visible(id)&&oans_hit_box(id).contains(p)))continue;
        auto& view=views[id];
        const bool overlay_available=nd_overlay_available(id);
        if(!nd_on[id]||!overlay_available) {
            if(!wheel_enters_oans()||config.test)continue;
            const bool at_minimum=overlay_available&&(!three_stage_nd()||magknight_can_open())&&
                (!ff767_nd()||ff767::minimum_nd_range(aircraft_data,id));
            if(!at_minimum||clicks<0) {
                if(wheel_controls_native_range()&&scroll_native_nd_range(id,clicks)) {
                    if(nd_on[id])close_oans_from_wheel(id);
                    return 1;
                }
                continue;
            }
            toggle_nd(id);
            if(!nd_on[id])continue;
            reset_zoom(view);
            status="OANS MAP ON";
            return 1;
        }
        if(p.y<status_bar_height())return 1;
        p.y-=status_bar_height();
        if(!config.test&&!scroll_nd_dropdown(view,ui_model(),p,clicks)&&!zoom_uses_buttons()) {
            for(int i=0;i<std::abs(std::clamp(clicks,-10,10));++i) {
                if(zoom(view,clicks>0))continue;
                if(wheel_enters_oans()&&clicks<0&&i==0)close_oans_from_wheel(id);
                break;
            }
        }
        return 1;
    }
    return 0;
}
void popup_draw(XPLMWindowID w,void*) {
    OANS_TRACE_SCOPE();
    OANS_TRACE("OpenGL capture/setup begin");
    DrawingState drawing_state(graphics,restore_graphics);
    OANS_TRACE("OpenGL capture/setup done");
    int l,t,r,b;XPLMGetWindowGeometry(w,&l,&t,&r,&b);const float bg[]={.035f,.05f,.065f};rect(l,b,r,t,bg);
    text(l+12,t-24,std::string("ToLiss OANS ")+version+" - EXPERIMENTAL",cyan);
    if(!enabled) {text(l+12,t-55,"PLUGIN DISABLED",amber);return;}
    text(l+12,t-68,"ND CONTROLS: MAP DATA / ARPT SEL / STATUS | LEFT CLICK MENU / LEFT OR RIGHT DRAG PAN");
    double size=std::min(r-l-24,t-b-150);if(size>50)render_rect(l+12,b+62,size,size,2,false);
    text(l+12,b+42,status.substr(0,100),amber);
    text(l+12,b+22,status.substr(0,100));
    text(l+12,b+6,"Airport input is inside ARPT SEL. Same controls on both NDs.",cyan);
}
bool popup_point(XPLMWindowID w,int x,int y,Vec2& p,bool outside=false) {
    int l,t,r,b;XPLMGetWindowGeometry(w,&l,&t,&r,&b);
    double size=std::min(r-l-24,t-b-150);
    if(size<=50)return false;
    p={(x-l-12)*600/size,(y-b-62)*600/size};
    return outside||(p.x>=0&&p.x<=600&&p.y>=0&&p.y<=600);
}
std::optional<Vec2> pointer_on_map(int id) {
    if(cursor_view!=id||XPLMGetElapsedTime()-cursor_seen>.25)return {};
    Vec2 p;
    if(id==2) {if(!XPLMGetWindowIsVisible(window)||!popup_point(window,cursor_x,cursor_y,p))return {};}
    else if(!nd_available(id)||!nd_point(id,cursor_x,cursor_y,p))return {};
    if(p.y<status_bar_height())return {};
    return p;
}
XPLMCursorStatus map_cursor(XPLMWindowID w,int x,int y,void*) {
    OANS_TRACE_SCOPE();
    cursor_view=-1;
    if(!enabled)return xplm_CursorDefault;
    Vec2 p;
    if(w==window) {if(popup_point(w,x,y,p)&&p.y>=status_bar_height())cursor_view=2;}
    else for(int side=0;side<2;++side)if(nd_available(side)&&nd_point(side,x,y,p)&&p.y>=status_bar_height()) {cursor_view=side;break;}
    if(cursor_view<0)return xplm_CursorDefault;
    cursor_x=x;cursor_y=y;cursor_seen=XPLMGetElapsedTime();return xplm_CursorHidden;
}
int popup_click(XPLMWindowID w,int x,int y,XPLMMouseStatus action,void*) {
    OANS_TRACE_SCOPE();OANS_TRACE("Mouse x="+std::to_string(x)+" y="+std::to_string(y)+" action="+std::to_string(action));
    if(!enabled)return 1;
    Vec2 p;
    if(popup_point(w,x,y,p,captured_view==2))pointer(2,p,{double(x),double(y)},action);
    else if(action==xplm_MouseDown&&input_owner==2)release_input();
    return 1;
}
int popup_right(XPLMWindowID w,int x,int y,XPLMMouseStatus action,void*) {
    if(pass_right_to_camera())return 0;
    OANS_TRACE_SCOPE();OANS_TRACE("Mouse x="+std::to_string(x)+" y="+std::to_string(y)+" action="+std::to_string(action));
    if(!enabled)return 1;
    if(captured_view==2&&action!=xplm_MouseDown) {
        Vec2 p;
        if(popup_point(w,x,y,p,true))pointer(2,p,{double(x),double(y)},action,false);
        else if(action==xplm_MouseUp) {gestures[2].clear();captured_view=-1;}
        return 1;
    }
    Vec2 p;if(popup_point(w,x,y,p))pointer(2,p,{double(x),double(y)},action,false);return 1;
}
int popup_wheel(XPLMWindowID w,int x,int y,int wheel,int clicks,void*) {
    OANS_TRACE_SCOPE();
    if(!enabled)return 1;
    Vec2 p;if(wheel==0&&popup_point(w,x,y,p)&&p.y>=status_bar_height()&&
        !scroll_nd_dropdown(views[2],ui_model(),{p.x,p.y-status_bar_height()},clicks)&&!zoom_uses_buttons())
        for(int i=0;i<std::abs(std::clamp(clicks,-10,10));++i)zoom(views[2],clicks>0);
    return 1;
}
void stop_advisory_test() {
    advisory_test.active=advisory_test.pending=false;advisory_test.airport.reset();advisory_test.hits.clear();
    advisory_test.message="Test stopped. Live runway detection restored.";
}
void finish_advisory_test() {
    if(!advisory_test.pending||!airport||airport->icao!=advisory_test.requested_airport)return;
    try {
        std::string selected;
        advisory_test.hits=test_runways(*airport,advisory_test.requested_runways,&selected);
        advisory_test.airport=airport;advisory_test.active=true;advisory_test.pending=false;
        const auto& id=advisory_test.hits.front().first;
        const auto found=std::find_if(airport->runways.begin(),airport->runways.end(),[&](const auto& r){return r.name==id;});
        const auto feature=std::find_if(map_features[0].begin(),map_features[0].end(),[&](const auto& f){return f.name==selected;});
        for(auto& view:views) {
            view.follow=false;view.center=(found->start+found->end)*.5;view.range_nm=.5;
            view.feature_kind=0;
            view.feature_selection=feature==map_features[0].end()?-1:static_cast<int>(feature-map_features[0].begin());
        }
        nd_on[0]=true;
        advisory_test.message="ACTIVE: "+airport->icao+" "+advisory_test.requested_runways+" / "+(advisory_test.steady?"STEADY":"BLINK");
        log("RWY AHEAD TEST enabled: "+airport->icao+" "+advisory_test.requested_runways);
    } catch(const std::exception& e) {stop_advisory_test();advisory_test.message=e.what();}
}
void start_advisory_test() {
    stop_advisory_test();
    if(!enabled) {advisory_test.message="PLUGIN DISABLED";return;}
    if(!index_ready) {advisory_test.message="Airport index is loading. Try again shortly.";return;}
    auto query=advisory_test.airport_query;
    query.erase(std::remove_if(query.begin(),query.end(),[](unsigned char c){return std::isspace(c);}),query.end());
    for(char& c:query)c=static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    const auto entry=find_airport(active_airport_index().entries(),query);
    if(!entry) {advisory_test.message="AIRPORT NOT FOUND: "+query;return;}
    if(advisory_test.runway_query.empty()) {advisory_test.message="ENTER A RUNWAY END, E.G. 02L";return;}
    advisory_test.requested_airport=entry->icao;advisory_test.requested_runways=advisory_test.runway_query;
    advisory_test.pending=true;advisory_test.message="Loading "+entry->icao+"...";
    manual_airport=true;
    if(airport&&airport->icao==entry->icao&&a350_map)finish_advisory_test();
    else request_airport(*entry);
}
void close_test_window() {
    if(!test_window)return;
    apply_oans_offset_field(true);oans_slider_drag=false;
    if(advisory_test.focused)XPLMTakeKeyboardFocus(nullptr);
    advisory_test.focused=false;XPLMSetWindowIsVisible(test_window,0);
}
void focus_test_field(int field) {
    if(advisory_test.field>=2)apply_oans_offset_field(true);
    release_input();advisory_test.field=field;advisory_test.replace=true;
    XPLMTakeKeyboardFocus(test_window);advisory_test.focused=true;
}
void toggle_test_window() {
    if(!test_window) {status="TEST WINDOW UNAVAILABLE";return;}
    if(XPLMGetWindowIsVisible(test_window)) {close_test_window();return;}
    if(advisory_test.airport_query.empty()&&airport)advisory_test.airport_query=airport->icao;
    if(advisory_test.runway_query.empty()&&airport&&!airport->runways.empty())advisory_test.runway_query=airport->runways.front().name;
    XPLMSetWindowIsVisible(test_window,1);focus_test_field(0);
}
const Box test_airport_box{140,232,532,266},test_runway_box{140,180,532,214};
const Box test_steady_box{20,132,330,164},test_enable_box{20,82,190,116},test_stop_box{204,82,362,116},test_close_box{376,82,532,116};
const Box test_offset_box{452,350,532,384},test_offset_slider{180,350,432,384},test_offset_reset{452,300,532,332};
const Box test_horizontal_box{452,480,532,514};
const Box test_move_left{20,432,110,466},test_move_right{120,432,210,466};
const Box test_move_up{220,432,310,466},test_move_down{320,432,410,466};
const Box test_diagnostics_box{302,540,532,574};
void test_draw(XPLMWindowID w,void*) {
    OANS_TRACE_SCOPE();
    OANS_TRACE("OpenGL capture/setup begin");
    DrawingState drawing_state(graphics,restore_graphics);
    OANS_TRACE("OpenGL capture/setup done");int l,t,r,b;XPLMGetWindowGeometry(w,&l,&t,&r,&b);
    const float bg[]={.035f,.05f,.065f},fill[]={.08f,.1f,.12f};rect(l,b,r,t,bg);
    auto button=[&](const Box& box,const std::string& label,bool selected=false) {
        const float* edge=selected?cyan:white;rect(l+box.l,b+box.b,l+box.r,b+box.t,edge);
        rect(l+box.l+1,b+box.b+1,l+box.r-1,b+box.t-1,fill);text(l+box.l+8,b+box.b+11,label,selected?cyan:white);
    };
    text(l+20,t-30,"OANS TEST",cyan);
    button(test_diagnostics_box,"Write diagnostics");
    text(l+20,b+520,"Report: interfaces.txt in the plugin folder.");
    text(l+20,b+496,"Horizontal: -600 left / +600 right",cyan);
    button(test_horizontal_box,oans_horizontal_query+(advisory_test.focused&&advisory_test.field==3?" |":""),advisory_test.focused&&advisory_test.field==3);
    button(test_move_left,"Left 25");button(test_move_right,"Right 25");
    button(test_move_up,"Up 25");button(test_move_down,"Down 25");
    text(l+20,b+404,"OANS button vertical offset (ND pixels)",cyan);
    text(l+20,b+362,"Y: -up / +down");
    rect(l+180,b+365,l+432,b+369,white);
    const double knob=l+180+(std::clamp(oans_vertical_offset,-oans_slider_limit,oans_slider_limit)+oans_slider_limit)*252.0/(2*oans_slider_limit);
    rect(knob-4,b+357,knob+4,b+377,cyan);
    button(test_offset_box,oans_offset_query+(advisory_test.focused&&advisory_test.field==2?" |":""),advisory_test.focused&&advisory_test.field==2);
    button(test_offset_reset,"Reset 0");
    text(l+20,b+334,"Y input: +/-600. Slider: +/-50 fine adjustment.");
    text(l+20,b+314,"Both NDs. Session only. Reset clears X and Y.");
    text(l+20,b+286,"RWY AHEAD TEST",cyan);
    text(l+20,b+244,"Airport");text(l+20,b+192,"Runway(s)");
    button(test_airport_box,advisory_test.airport_query+(advisory_test.focused&&advisory_test.field==0?" |":""),advisory_test.focused&&advisory_test.field==0);
    button(test_runway_box,advisory_test.runway_query+(advisory_test.focused&&advisory_test.field==1?" |":""),advisory_test.focused&&advisory_test.field==1);
    button(test_steady_box,advisory_test.steady?"[x] Steady display (screenshot)":"[ ] Steady display (blink enabled)",advisory_test.steady);
    button(test_enable_box,"Enable test",advisory_test.active);button(test_stop_box,"Stop test");button(test_close_box,"Close");
    text(l+20,b+57,advisory_test.message.substr(0,66),advisory_test.active?green:amber);
    text(l+20,b+34,"Example: ZUCK / 02L or 02L,02R. TAB switches fields.");
    text(l+20,b+14,"Close keeps test active. Stop test returns to live warnings.",cyan);
}
void test_key(XPLMWindowID w,char key,XPLMKeyFlags flags,char virtual_key,void*,int losing) {
    OANS_TRACE_SCOPE();
    if(losing) {apply_oans_offset_field(true);advisory_test.focused=false;return;}
    if(w!=test_window||!enabled||!XPLMGetWindowIsVisible(w)||!(flags&xplm_DownFlag))return;
    if(key==27) {close_test_window();return;}
    if(key==9) {focus_test_field((advisory_test.field+1)%4);return;}
    if(advisory_test.field>=2) {
        auto& offset_query=advisory_test.field==3?oans_horizontal_query:oans_offset_query;
        if(key==13) {apply_oans_offset_field(true);advisory_test.replace=true;return;}
        if((flags&xplm_ControlFlag)&&(virtual_key==XPLM_VK_A||key=='a'||key=='A')) {advisory_test.replace=true;return;}
        if(flags&xplm_ControlFlag)return;
        if(key==8) {
            if(advisory_test.replace)offset_query.clear();else if(!offset_query.empty())offset_query.pop_back();
            advisory_test.replace=false;apply_oans_offset_field();return;
        }
        if((key>='0'&&key<='9')||key=='-'||key=='+') {
            if(advisory_test.replace)offset_query.clear();
            advisory_test.replace=false;
            if(offset_query.size()<4&&((key!='-'&&key!='+')||offset_query.empty()))offset_query+=key;
            apply_oans_offset_field();
        }
        return;
    }
    if(key==13) {start_advisory_test();return;}
    auto& field=advisory_test.field==0?advisory_test.airport_query:advisory_test.runway_query;
    if(flags&xplm_ControlFlag) {
        if(virtual_key==XPLM_VK_A||key=='a'||key=='A') {advisory_test.replace=true;return;}
#ifdef _WIN32
        if(virtual_key==XPLM_VK_V&&OpenClipboard(nullptr)) {
            if(auto data=GetClipboardData(CF_UNICODETEXT))if(auto ptr=static_cast<const wchar_t*>(GlobalLock(data))) {
                if(advisory_test.replace)field.clear();
                for(size_t i=0;ptr[i]&&field.size()<(advisory_test.field==0?8u:32u);++i) {
                    wchar_t c=ptr[i];if(c<128&&(std::isalnum(static_cast<unsigned char>(c))||c==' '||c==','||c=='/'||c=='-'))field+=static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
                }
                GlobalUnlock(data);advisory_test.replace=false;
            }
            CloseClipboard();
        }
#else
        if(virtual_key==XPLM_VK_V||key=='v'||key=='V') {
            if(advisory_test.replace)field.clear();
            for(unsigned char c:clipboard_text()) {
                if(field.size()>=(advisory_test.field==0?8u:32u))break;
                if(c<128&&(std::isalnum(c)||c==' '||c==','||c=='/'||c=='-'))field+=static_cast<char>(std::toupper(c));
            }
            advisory_test.replace=false;
        }
#endif
        return;
    }
    if(key==8) {if(advisory_test.replace)field.clear();else if(!field.empty())field.pop_back();advisory_test.replace=false;return;}
    if(std::isalnum(static_cast<unsigned char>(key))||key==' '||key==','||key=='/'||key=='-') {
        if(advisory_test.replace)field.clear();
        advisory_test.replace=false;
        if(field.size()<(advisory_test.field==0?8u:32u))field+=static_cast<char>(std::toupper(static_cast<unsigned char>(key)));
    }
}
int test_click(XPLMWindowID w,int x,int y,XPLMMouseStatus action,void*) {
    OANS_TRACE_SCOPE();OANS_TRACE("Mouse x="+std::to_string(x)+" y="+std::to_string(y)+" action="+std::to_string(action));
    if(!enabled)return 1;
    int l,t,r,b;XPLMGetWindowGeometry(w,&l,&t,&r,&b);Vec2 p{double(x-l),double(y-b)};
    if(action==xplm_MouseDown&&test_offset_slider.contains(p)) {
        focus_test_field(2);oans_slider_drag=true;
    }
    if(oans_slider_drag) {
        set_oans_vertical_offset(static_cast<int>(std::lround((std::clamp(p.x,180.0,432.0)-180)*(2*oans_slider_limit)/252-oans_slider_limit)));
        if(action==xplm_MouseUp)oans_slider_drag=false;
        return 1;
    }
    if(action!=xplm_MouseDown)return 1;
    if(test_diagnostics_box.contains(p))diagnostics();
    else if(test_offset_box.contains(p))focus_test_field(2);
    else if(test_horizontal_box.contains(p))focus_test_field(3);
    else if(test_offset_reset.contains(p)) {apply_oans_offset_field(true);set_oans_horizontal_offset(0);set_oans_vertical_offset(0);advisory_test.replace=true;}
    else if(test_move_left.contains(p)||test_move_right.contains(p)||test_move_up.contains(p)||test_move_down.contains(p)) {
        apply_oans_offset_field(true);
        if(test_move_left.contains(p))set_oans_horizontal_offset(oans_horizontal_offset-25);
        if(test_move_right.contains(p))set_oans_horizontal_offset(oans_horizontal_offset+25);
        if(test_move_up.contains(p))set_oans_vertical_offset(oans_vertical_offset-25);
        if(test_move_down.contains(p))set_oans_vertical_offset(oans_vertical_offset+25);
        advisory_test.replace=true;
    }
    else if(test_airport_box.contains(p))focus_test_field(0);
    else if(test_runway_box.contains(p))focus_test_field(1);
    else if(test_steady_box.contains(p)) {
        advisory_test.steady=!advisory_test.steady;
        if(advisory_test.active)advisory_test.message="ACTIVE: "+advisory_test.requested_airport+" "+advisory_test.requested_runways+" / "+(advisory_test.steady?"STEADY":"BLINK");
    }
    else if(test_enable_box.contains(p))start_advisory_test();
    else if(test_stop_box.contains(p))stop_advisory_test();
    else if(test_close_box.contains(p))close_test_window();
    return 1;
}
int test_wheel(XPLMWindowID w,int x,int y,int,int clicks,void*) {
    if(w!=test_window||!enabled||!XPLMGetWindowIsVisible(w))return 1;
    int l,t,r,b;XPLMGetWindowGeometry(w,&l,&t,&r,&b);Vec2 p{double(x-l),double(y-b)};
    if(test_offset_slider.contains(p)||test_offset_box.contains(p)) {
        set_oans_vertical_offset(oans_vertical_offset+std::clamp(clicks,-40,40));
        advisory_test.replace=true;
    } else if(test_horizontal_box.contains(p)) {
        set_oans_horizontal_offset(oans_horizontal_offset+std::clamp(clicks,-40,40));
        advisory_test.replace=true;
    }
    return 1;
}
const Box route_field{20,144,406,184},route_speed_field{552,144,620,184},route_nd{20,88,213,124},
    route_plan_button{223,88,416,124},route_auto_taxi{426,88,620,124};
bool taxi_active() {return auto_taxi.state!=AutoTaxi::State::off;}
void release_btv_brakes() {
    if(btv_refs.owned&&btv_refs.brake_override.get()==1) {
        XPLMSetDataf(btv_refs.left_brake.id,0);
        XPLMSetDataf(btv_refs.right_brake.id,0);
        XPLMSetDatai(btv_refs.brake_override.id,0);
    }
    btv_refs.owned=false;
    btv_refs.brake_response_wait=0;
}
void disengage_btv(RouteMessage message={},bool complete=false) {
    release_btv_brakes();
    if(btv_form.target&&!message.english.empty())log("BTV: "+message.english);
    btv_refs={};
    btv_form.target.reset();btv_form.loading=false;btv_form.rollout={};
    btv_form.airport_data.reset();
    btv_form.exit_track.clear();
    btv_form.auto_taxi_armed=false;
    btv_form.waiting_for_position=false;
    btv_handoff.reset();
    btv_form.error=std::move(message);btv_form.complete=complete;
}
bool bind_btv_controls() {
    if(!aircraft_ok||!aircraft_backend||std::strcmp(aircraft_backend->id,"toliss")!=0)return false;
    auto& r=btv_refs;
    r.brake_override.bind("AirbusFBW/BrakePedalInputOverride");
    r.left_brake.bind("AirbusFBW/BrakePedalInputLeft");r.right_brake.bind("AirbusFBW/BrakePedalInputRight");
    if(!r.brake_override.writable||!(r.brake_override.type&xplmType_Int)||
       !r.left_brake.writable||!(r.left_brake.type&xplmType_Float)||
       !r.right_brake.writable||!(r.right_brake.type&xplmType_Float))return false;
    r.external_override.bind("sim/operation/override/override_toe_brakes");
    r.manual_left.bind("sim/cockpit2/controls/left_brake_ratio");r.manual_right.bind("sim/cockpit2/controls/right_brake_ratio");
    r.parking.bind("AirbusFBW/ParkBrake");r.replay.bind("sim/time/is_in_replay");r.time_scale.bind("sim/time/sim_speed");
    r.heading.bind("sim/flightmodel/position/true_psi");r.lever.bind("sim/flightmodel/engine/ENGN_thro");
    r.reverse.bind("sim/flightmodel2/engines/thrust_reverser_deploy_ratio");
    r.spoilers.bind("sim/flightmodel2/wing/speedbrake1_deg");r.friction.bind("sim/weather/region/runway_friction");
    r.spoilers_deployed.bind("AirbusFBW/SpdBrakeDeployed");
    r.total_left.bind("AirbusFBW/TotLeftBrake");r.total_right.bind("AirbusFBW/TotRightBrake");
    r.pilot_axes.bind("sim/joystick/joy_mapped_axis_value");r.pilot_axes_available.bind("sim/joystick/joy_mapped_axis_avail");
    r.autobrakes[0].bind("AirbusFBW/AutoBrkLo");r.autobrakes[1].bind("AirbusFBW/AutoBrkMed");r.autobrakes[2].bind("AirbusFBW/AutoBrkMax");
    for(const auto* ref:{&r.external_override,&r.manual_left,&r.manual_right,&r.parking,&r.replay,&r.time_scale,&r.heading,&r.friction})
        if(!ref->numeric())return false;
    for(const auto& ref:r.autobrakes)if(!ref.numeric())return false;
    return r.lever.numeric(1)&&r.reverse.numeric(1)&&r.spoilers.numeric(3)&&r.pilot_axes.numeric(7)&&
           r.pilot_axes_available.numeric(7)&&dr("ground").numeric(2)&&dr("speed").numeric()&&dr("paused").numeric();
}
bool pilot_brake_axis(const Ref& axes,const Ref& available) {
    for(int axis:{6,7})if(available.get(axis)>0&&axes.get(axis)>.05)return true;
    return false;
}
bool btv_brakes_available(const BtvRefs& r=btv_refs) {
    return !taxi_active()&&r.brake_override.get()==(r.owned?1:0)&&r.external_override.get()==0;
}
bool btv_manual_braking(const BtvRefs& r=btv_refs) {
    return r.parking.get()>.05||pilot_brake_axis(r.pilot_axes,r.pilot_axes_available)||
           (!r.owned&&(r.manual_left.get()>.05||r.manual_right.get()>.05))||
           std::any_of(r.autobrakes.begin(),r.autobrakes.end(),[](const Ref& ref){return ref.get()>.05;});
}
bool btv_go_around(bool on_ground) {
    for(int i:{0,1})if(btv_refs.reverse.get(i)<.1&&btv_refs.lever.get(i)>(on_ground?.35:.85))return true;
    return false;
}
void complete_btv() {
    std::optional<BtvTaxiHandoff> handoff;
    if(btv_form.auto_taxi_armed&&btv_form.airport_data&&!btv_form.exit_track.empty()) {
        handoff.emplace(BtvTaxiHandoff{std::move(btv_form.airport_data),std::move(btv_form.exit_track),btv_form.runway,btv_refs});
        handoff->sensors.owned=false;
    }
    disengage_btv({"BTV complete. Exit speed reached.","BTV 完成，已达到出口目标速度。"},true);
    btv_handoff=std::move(handoff);
}
void update_btv(double elapsed) {
    if(!btv_form.target) {
        if(btv_form.auto_taxi_armed&&!btv_form.loading&&(value("ground",1)>0||value("ground",2)>0))
            disengage_btv();
        return;
    }
    if(!btv_brakes_available()||btv_manual_braking()) {
        disengage_btv({"BTV off. Brakes taken over.","BTV 已退出，刹车已交还。"});return;
    }
    if(btv_refs.replay.get()!=0) {
        disengage_btv({"BTV off. Replay active.","BTV 已退出，模拟器正在回放。"});return;
    }
    if(btv_refs.time_scale.get()!=1) {
        disengage_btv({"BTV off. Simulation speed is not 1x.","BTV 已退出，模拟速率须为 1 倍。"});return;
    }
    if(value("paused")!=0||elapsed==0)return;
    const bool left_main=value("ground",1)>0,right_main=value("ground",2)>0;
    const bool main_ground=left_main||right_main;
    const bool position_ready=aircraft_position_ready();
    if(!position_ready) {
        if(!main_ground&&value("ground",0)<=0&&btv_form.rollout.state==BtvRollout::State::armed) {
            if(!btv_form.waiting_for_position)log("BTV: waiting for aircraft navigation position");
            btv_form.waiting_for_position=true;
        } else disengage_btv({"BTV off. Aircraft position unavailable.","BTV 已退出，机载位置不可用。"});
        return;
    }
    if(btv_form.waiting_for_position) {
        btv_form.waiting_for_position=false;
        log("BTV: aircraft navigation position restored");
    }
    if(btv_go_around(main_ground)) {
        disengage_btv({"BTV off. Forward thrust applied.","BTV 已退出，检测到前向推力。"});return;
    }
    const auto& runway=btv_form.runway;
    const auto origin=btv_form.airport_origin;
    const auto position=runway.station(local(value("lat"),value("lon"),origin.lat,origin.lon));
    const auto axis=runway.axis();
    const double heading=btv_refs.heading.get(),speed=value("speed"),friction=btv_refs.friction.get();
    if(!std::isfinite(heading)||!std::isfinite(speed)||speed<0||!std::isfinite(friction)||friction<0||friction>15) {
        disengage_btv({"BTV off. Invalid flight data.","BTV 已退出，飞行数据无效。"});return;
    }
    const double heading_error=std::remainder(heading-std::atan2(axis.x,axis.y)*180/pi,360.0);
    bool spoilers=btv_refs.spoilers_deployed.get()>0;
    for(int i=0;i<4;++i)spoilers|=std::abs(btv_refs.spoilers.get(i))>=15;
    auto& rollout=btv_form.rollout;
    rollout.step(*btv_form.target,position,speed,heading_error,runway.length(),runway.width,main_ground,
                 left_main&&right_main&&value("ground",0)>0,spoilers,friction,elapsed);
    using State=BtvRollout::State;
    switch(rollout.state) {
        case State::complete:
            if(left_main&&right_main&&value("ground",0)>0)complete_btv();
            else disengage_btv({"BTV complete. Take control.","BTV 已完成，请接管。"},true);
            return;
        case State::missed:disengage_btv({"BTV target missed. Brake manually.","未达到 BTV 目标，请手动刹车。"});return;
        case State::disengaged:disengage_btv({"BTV off. Check runway and touchdown.","BTV 已退出，请检查跑道和接地。"});return;
        default:break;
    }
    if(rollout.pedal<=0) {release_btv_brakes();return;}
    auto& r=btv_refs;
    if(!r.owned) {
        XPLMSetDatai(r.brake_override.id,1);
        if(r.brake_override.get()!=1) {
            disengage_btv({"BTV off. Cannot acquire brakes.","BTV 已退出，无法接管刹车。"});return;
        }
        r.owned=true;
        log("BTV: brake control acquired");
    }
    const auto pedal=static_cast<float>(rollout.pedal);
    XPLMSetDataf(r.left_brake.id,pedal);XPLMSetDataf(r.right_brake.id,pedal);
    const bool no_response=pedal>.3f&&r.total_left.numeric()&&r.total_right.numeric()&&
        (r.total_left.get()<.02||r.total_right.get()<.02);
    r.brake_response_wait=no_response?r.brake_response_wait+elapsed:0;
    if(r.brake_response_wait>1.5)
        disengage_btv({"BTV off. Brakes not responding.","BTV 已退出，刹车没有响应。"});
}
void write_taxi_controls(const TaxiControl& control,double elapsed=0) {
    if(taxi_refs.toliss) {
        // Use the same tiller and low-power mapping as the online ToLiss test.
        const float tiller=static_cast<float>(std::copysign(
            std::pow(std::min(1.0,std::abs(control.steering)/75),1/2.535),control.steering));
        // Blend in the low-power offset over the first 8% instead of stepping off idle.
        const float power=static_cast<float>(std::min(.145,
            .061*std::clamp(control.throttle/.08,0.0,1.0)+.38*control.throttle));
        float inputs[]={power,power,0,0,power};
        XPLMSetDataf(taxi_refs.steer.id,tiller);
        XPLMSetDatavf(taxi_refs.throttle.id,inputs,0,5);
        XPLMSetDataf(taxi_refs.left_brake.id,static_cast<float>(control.brake));
        XPLMSetDataf(taxi_refs.right_brake.id,static_cast<float>(control.brake));
        return;
    }
    float angle=static_cast<float>(control.steering);
    XPLMSetDatavf(taxi_refs.steer.id,&angle,taxi_refs.gear,1);
    const auto current=taxi_refs.steer_actual.get(taxi_refs.gear);
    const auto travel=AutoTaxi::steering_rate*std::clamp(elapsed,0.0,.15);
    float actual=static_cast<float>(current+std::clamp(angle-current,-travel,travel));
    XPLMSetDatavf(taxi_refs.steer_actual.id,&actual,taxi_refs.gear,1);
    std::array<float,16> power;
    power.fill(static_cast<float>(control.throttle));
    XPLMSetDatavf(taxi_refs.throttle.id,power.data(),0,taxi_refs.engine_count);
    XPLMSetDataf(taxi_refs.left_brake.id,static_cast<float>(control.brake));
    XPLMSetDataf(taxi_refs.right_brake.id,static_cast<float>(control.brake));
    if(taxi_refs.magknight)taxi_refs.magknight_brakes_written=true;
}
void release_auto_taxi() {
    if(taxi_refs.owned) {
        if(taxi_refs.toliss||taxi_refs.throttle_override.get()==1) {
            std::array<float,16> idle{};
            XPLMSetDatavf(taxi_refs.throttle.id,idle.data(),0,taxi_refs.toliss?5:taxi_refs.engine_count);
        }
        const auto brake_override=taxi_refs.brake_override.get();
        if(brake_override==1||(taxi_refs.magknight_brakes_written&&brake_override==0)) {
            XPLMSetDataf(taxi_refs.left_brake.id,0);
            XPLMSetDataf(taxi_refs.right_brake.id,0);
        }
        if(taxi_refs.toliss&&taxi_refs.steer_override.get()==1)XPLMSetDataf(taxi_refs.steer.id,0);
        for(const Ref* ref:{&taxi_refs.steer_override,&taxi_refs.brake_override,&taxi_refs.throttle_override})
            if(ref->id&&!taxi_refs.aircraft_owns_override(*ref)&&ref->get()==1)ref->set_detent(0);
    }
    taxi_refs={};auto_taxi={};taxi_message={};
}
bool bind_taxi_controls() {
    auto& r=taxi_refs;
    r={};
    if(aircraft_backend&&std::strcmp(aircraft_backend->id,"toliss")==0)r.parking.bind("AirbusFBW/ParkBrake");
    r.toliss=r.parking.numeric();
    r.zibo=aircraft_backend&&std::strcmp(aircraft_backend->id,"zibo")==0;
    r.magknight=aircraft_backend&&std::strcmp(aircraft_backend->id,"magknight")==0;
    if(r.zibo) {
        // Zibo owns the simulator overrides. Its external-control switches
        // release the corresponding outputs for plugins without clearing them.
        r.zibo_sim_overrides[0].bind("sim/operation/override/override_wheel_steer");
        r.zibo_sim_overrides[1].bind("sim/operation/override/override_toe_brakes");
        r.zibo_sim_overrides[2].bind("sim/operation/override/override_throttles");
        r.steer_override.bind("laminar/B738/nosewheel_steer_override");
        r.brake_override.bind("laminar/B738/toe_brake_override");
        r.throttle_override.bind("laminar/B738/throttle_override");
        r.parking.bind("laminar/B738/parking_brake_pos");
    } else {
        r.steer_override.bind(r.toliss?"AirbusFBW/TillerInputOverride":"sim/operation/override/override_wheel_steer");
        r.brake_override.bind(r.toliss?"AirbusFBW/BrakePedalInputOverride":"sim/operation/override/override_toe_brakes");
        if(!r.toliss)r.throttle_override.bind("sim/operation/override/override_throttles");
    }
    const int override_types=r.zibo?xplmType_Int|xplmType_Float|xplmType_Double:xplmType_Int;
    for(const Ref* ref:{&r.steer_override,&r.brake_override,&r.throttle_override}) {
        if(r.toliss&&ref==&r.throttle_override)continue;
        // Magknight keeps steering and throttle overridden. Its outputs can be
        // updated in the flight loop while the aircraft retains both switches.
        const bool aircraft_owned=r.aircraft_owns_override(*ref);
        if(!(ref->type&override_types)||(!aircraft_owned&&!ref->writable)||ref->get()!=(aircraft_owned?1:0)) {
            log(std::string("Auto taxi: ")+(ref==&r.steer_override?"steering":ref==&r.brake_override?"brake":"throttle")+
                " override unavailable or occupied (type="+std::to_string(ref->type)+
                ", writable="+std::to_string(ref->writable)+", value="+std::to_string(ref->get())+")");
            return false;
        }
    }
    r.steer.bind(r.toliss?"AirbusFBW/TillerOvrdValue":"sim/flightmodel2/gear/tire_steer_command_deg");
    r.steer_actual.bind("sim/flightmodel2/gear/tire_steer_actual_deg");
    r.left_brake.bind(r.toliss?"AirbusFBW/BrakePedalInputLeft":"sim/cockpit2/controls/left_brake_ratio");
    r.right_brake.bind(r.toliss?"AirbusFBW/BrakePedalInputRight":"sim/cockpit2/controls/right_brake_ratio");
    r.throttle.bind(r.toliss?"AirbusFBW/throttle_input":"sim/flightmodel/engine/ENGN_thro_use");
    if(!r.steer.writable||!(r.steer.type&(r.toliss?xplmType_Float:xplmType_FloatArray))||
       !(r.steer_actual.type&xplmType_FloatArray)||(!r.toliss&&!r.steer_actual.writable)||
       !r.throttle.writable||!(r.throttle.type&xplmType_FloatArray))return false;
    for(const Ref* ref:{&r.left_brake,&r.right_brake})
        if(!ref->writable||!(ref->type&xplmType_Float))return false;
    r.steerable.bind("sim/aircraft/overflow/acf_gear_steers");
    r.gear_z.bind("sim/aircraft/parts/acf_gear_znodef");
    r.steering_limit.bind("sim/aircraft/gear/acf_nw_steerdeg1");
    r.engines.bind("sim/aircraft/engine/acf_num_engines");
    r.running.bind("sim/flightmodel2/engines/engine_is_burning_fuel");
    r.n1.bind("sim/flightmodel2/engines/N1_percent");
    r.lever.bind("sim/flightmodel/engine/ENGN_thro");
    if(!r.toliss&&!r.zibo) {
        r.parking.bind("sim/flightmodel/controls/parkbrake");
        r.parking_valve.bind("sim/cockpit2/controls/park_brake_valve");
    }
    r.pilot_axes.bind("sim/joystick/joy_mapped_axis_value");
    r.pilot_axes_available.bind("sim/joystick/joy_mapped_axis_avail");
    if(r.toliss) {
        r.pilot_tiller[0].bind("ckpt/tillerComm");
        r.pilot_tiller[1].bind("ckpt/tillerCommFO");
    }
    r.replay.bind("sim/time/is_in_replay");
    r.time_scale.bind("sim/time/sim_speed");
    r.yaw_rate.bind("sim/flightmodel/position/R");
    if(!r.engines.numeric()||!r.parking.numeric()||!r.replay.numeric()||!r.time_scale.numeric()||!r.yaw_rate.numeric())return false;
    r.engine_count=static_cast<int>(r.engines.get());
    if(r.engine_count<1||r.engine_count>16||(r.toliss&&r.engine_count!=2)||
       !r.throttle.has(r.toliss?4:r.engine_count-1)||
       !r.running.numeric(r.engine_count-1)||!r.lever.numeric(r.engine_count-1))return false;
    double front=std::numeric_limits<double>::infinity(),back=-front;
    for(int i=0;i<dr("ground").count;++i) {
        if(value("ground",i)<=0||!r.gear_z.numeric(i)||!r.steerable.numeric(i))continue;
        const auto z=r.gear_z.get(i);
        back=std::max(back,z);
        if((r.toliss||r.steer.has(i))&&r.steer_actual.has(i)&&r.steerable.get(i)>0&&z<front){r.gear=i;front=z;}
    }
    r.wheelbase=back-front;
    r.max_steering=r.toliss?55:std::min(r.steering_limit.get(),60.0);
    return r.gear>=0&&std::isfinite(r.wheelbase)&&r.wheelbase>1&&r.max_steering>=5;
}
bool taxi_data_valid() {
    if(taxi_refs.zibo&&std::any_of(taxi_refs.zibo_sim_overrides.begin(),taxi_refs.zibo_sim_overrides.end(),
        [](const Ref& ref){return ref.get()!=1;}))return false;
    if(taxi_refs.magknight&&(taxi_refs.steer_override.get()!=1||taxi_refs.throttle_override.get()!=1))return false;
    if(taxi_refs.owned&&!taxi_refs.zibo&&!taxi_refs.magknight&&(taxi_refs.steer_override.get()!=1||taxi_refs.brake_override.get()!=1||
       (!taxi_refs.toliss&&taxi_refs.throttle_override.get()!=1)))return false;
    return taxi_position_ready()&&dr("speed").numeric()&&dr("psi").numeric()&&value("ground",taxi_refs.gear)>0&&
        value("paused")==0&&taxi_refs.replay.get()==0&&taxi_refs.time_scale.get()==1&&
        std::isfinite(value("speed"))&&value("speed")>=0&&std::isfinite(value("psi"))&&
        std::isfinite(taxi_refs.yaw_rate.get())&&std::isfinite(taxi_refs.steer_actual.get(taxi_refs.gear));
}
bool check_taxi_control(bool renew) {
    if(taxi_refs.magknight) {
        // The aircraft resets the toe-brake override between our flight loops.
        const auto& brake=taxi_refs.brake_override;
        const auto value=brake.get();
        return value==1||(renew&&value==0&&brake.set_detent(1)&&brake.get()==1);
    }
    if(!taxi_refs.zibo)return true;
    for(const Ref* ref:{&taxi_refs.steer_override,&taxi_refs.brake_override,&taxi_refs.throttle_override}) {
        const auto value=ref->get();
        if(value!=1&&!(renew&&value==0&&ref->set_detent(1)&&ref->get()==1))return false;
    }
    return true;
}
constexpr double taxi_idle_lever_limit=.04;
bool taxi_levers_within(double forward_limit) {
    for(int i=0;i<taxi_refs.engine_count;++i) {
        const double lever=taxi_refs.lever.get(i);
        if(!(lever>=-taxi_idle_lever_limit&&lever<=forward_limit))return false;
    }
    return true;
}
bool taxi_parking_brake_set() {
    return taxi_refs.parking.get()>.05||taxi_refs.parking_valve.get()>0;
}
bool taxi_pilot_braking() {
    // X-Plane's mapped left and right toe axes remain independent of brake overrides.
    return pilot_brake_axis(taxi_refs.pilot_axes,taxi_refs.pilot_axes_available);
}
constexpr float taxi_tiller_deadzone=.15f;
bool taxi_pilot_tiller_axis() {
    const auto& r=taxi_refs;
    // Captain/copilot tiller axes.
    for(int axis:{37,73})
        if(r.pilot_axes_available.get(axis)>0&&std::abs(r.pilot_axes.get(axis))>taxi_tiller_deadzone)return true;
    return false;
}
bool taxi_tiller_off_center() {
    const auto& r=taxi_refs;
    return taxi_pilot_tiller_axis()||std::any_of(r.pilot_tiller.begin(),r.pilot_tiller.end(),[](const Ref& input) {
        return std::abs(input.get())>taxi_tiller_deadzone;
    });
}
void cancel_auto_taxi_for_steering() {
    release_auto_taxi();
    taxi_message={"Manual steering. Auto taxi off.","检测到人工转向，自动滑行已退出。"};
}
void cancel_auto_taxi_for_brake(bool parking) {
    release_auto_taxi();
    taxi_message=parking?RouteMessage{"Parking brake set. Auto taxi off.","驻车刹车已设定，自动滑行已关闭。"}:
        RouteMessage{"Manual braking. Auto taxi off.","已手动刹车，自动滑行已关闭。"};
}
int taxi_brake_command(XPLMCommandRef,XPLMCommandPhase phase,void* parking) {
    if(phase!=xplm_CommandEnd) {
        if(btv_handoff)btv_handoff->command_input=true;
        if(taxi_active())cancel_auto_taxi_for_brake(parking!=nullptr);
        if(btv_form.target||btv_form.loading||btv_form.auto_taxi_armed)
            disengage_btv({"BTV off. Manual braking.","检测到人工刹车，BTV 已退出。"});
    }
    return 1;
}
std::optional<double> taxi_peak_n1() {
    const auto& r=taxi_refs;
    if(!(r.n1.type&xplmType_FloatArray)||!r.n1.has(r.engine_count-1))return {};
    bool running=false;double peak=0;
    for(int i=0;i<r.engine_count;++i) {
        const double n1=r.n1.get(i,std::numeric_limits<double>::quiet_NaN());
        const bool burning=r.running.get(i)>0;
        if(!std::isfinite(n1)||n1<0||(burning&&n1==0))return {};
        running|=burning;peak=std::max(peak,n1);
    }
    if(!running)return {};
    return peak;
}
bool acquire_auto_taxi(double n1,XPLMCommandRef release_parking=nullptr,bool rolling=false) {
    for(const Ref* ref:{&taxi_refs.steer_override,&taxi_refs.brake_override,&taxi_refs.throttle_override})
        if(ref->id&&!taxi_refs.aircraft_owns_override(*ref))ref->set_detent(1);
    taxi_refs.owned=true;
    if(!taxi_data_valid()||!check_taxi_control(false)) {
        release_auto_taxi();taxi_message={"Unable to take taxi control.","无法接管自动滑行操纵。"};return false;
    }
    taxi_message={};
    taxi_refs.n1_governor.reset(n1);
    taxi_refs.waiting_for_idle=rolling&&!taxi_levers_within(taxi_idle_lever_limit);
    if(!rolling)write_taxi_controls({0,0,1,0});
    if(release_parking) {
        taxi_refs.parking_release_time=1.5;
        taxi_message={"Releasing parking brake.","正在解除驻车刹车。"};
        XPLMCommandOnce(release_parking);
    }
    return true;
}
void update_btv_taxi_handoff(double dt) {
    if(!btv_handoff||value("paused")!=0||!std::isfinite(dt)||dt<=0)return;
    auto& handoff=*btv_handoff;
    handoff.elapsed+=dt;
    if(handoff.elapsed>BtvTaxiHandoff::window+1e-6) {
        disengage_btv({"Auto taxi handoff timed out. Taxi manually.","自动滑行交接超时，请手动滑行。"});return;
    }
    const bool command_input=handoff.command_input;
    handoff.command_input=false;
    const auto& sensors=handoff.sensors;
    const double speed=value("speed");
    if(command_input||dt>.5||!btv_brakes_available(sensors)||btv_manual_braking(sensors)||
       !(sensors.reverse.get(0)<.05&&sensors.reverse.get(1)<.05)||
       value("ground",0)<=0||value("ground",1)<=0||value("ground",2)<=0||speed>AutoTaxi::turn_limit) {
        handoff.ready_since.reset();return;
    }
    if(!handoff.controls_bound)handoff.controls_bound=bind_taxi_controls();
    if(!handoff.controls_bound||taxi_refs.steer_override.get()!=0||!taxi_data_valid()||
       !taxi_levers_within(BtvTaxiHandoff::lever_limit)||taxi_tiller_off_center()) {
        handoff.ready_since.reset();return;
    }
    const auto n1=taxi_peak_n1();
    if(!n1||*n1>=TaxiN1Governor::limit) {handoff.ready_since.reset();return;}
    const auto& data=*handoff.airport;
    const auto position=local(value("lat"),value("lon"),data.lat,data.lon);
    const auto capture=btv_exit_capture(data,handoff.track,handoff.runway,position,sensors.heading.get());
    if(!capture) {handoff.ready_since.reset();return;}
    if(!handoff.ready_since)handoff.ready_since=handoff.elapsed;
    if(handoff.elapsed-*handoff.ready_since+1e-6<BtvTaxiHandoff::stable_required)return;
    if(!auto_taxi.arm(capture->track,position,speed,true,capture->metres,true,8.5*kt)) {
        disengage_btv({"Cannot join the painted exit. Taxi manually.","无法接入出口标线，请手动滑行。"});return;
    }
    taxi_refs.airport_data=std::move(handoff.airport);
    btv_handoff.reset();
    if(acquire_auto_taxi(*n1,nullptr,true)) {
        btv_form.error={"BTV complete. Auto taxi engaged.","BTV 完成，已接入自动滑行。"};
        log("BTV: auto taxi handoff complete");
    } else {
        btv_form.error=taxi_message;btv_form.complete=false;
    }
}
std::shared_ptr<const Airport> route_airport(const std::string& icao,RouteMessage& message) {
    if(airport&&airport->icao==icao)return airport;
    if(!index_ready) {
        message={"Airport index is loading. Try again shortly.","正在加载机场索引，请稍后重试。"};return {};
    }
    const auto entry=icao.empty()?active_airport_index().nearest(value("lat"),value("lon")):
        find_airport(unfiltered_airport_index.entries(),icao);
    if(!entry) {message={"Airport not found.","找不到机场。"};return {};}
    if(airport&&airport->icao==entry->icao)return airport;
    if(advisory_airport&&advisory_airport->icao==entry->icao)return advisory_airport;
    try {return std::make_shared<Airport>(load_airport(*entry));}
    catch(const std::exception& e) {
        log(std::string("Taxi route airport load failed: ")+e.what());
        message={"Could not read airport scenery.","无法读取机场地景。"};return {};
    }
}
double route_heading_deg() {
    return dr("psi").numeric()?value("psi"):std::numeric_limits<double>::quiet_NaN();
}
double route_ground_speed_mps() {
    return dr("speed").numeric()?value("speed"):std::numeric_limits<double>::quiet_NaN();
}
void toggle_auto_taxi() {
    using State=AutoTaxi::State;
    if(auto_taxi.state==State::holding) {release_auto_taxi();return;}
    if(taxi_active()) {if(auto_taxi.state==State::driving)auto_taxi.stop();return;}
    if(btv_handoff)disengage_btv();
    if(btv_form.target||btv_form.loading) {
        taxi_message={"Disarm BTV before auto taxi.","请先解除 BTV 预位再开启自动滑行。"};return;
    }
    if(!taxi_position_ready()) {
        taxi_message={"Current aircraft position is not available.","当前位置尚未可用。"};return;
    }
    const auto parsed=parse_route_input(route_query);
    if(!parsed.error.empty()) {taxi_message={parsed.error,parsed.error_chinese};return;}
    const auto tokens=route_tokens(parsed.path);
    if(tokens.empty()) {
        taxi_message={"Enter a taxi route first.","请先输入滑行路线。"};return;
    }
    auto data=route_airport(parsed.icao,taxi_message);
    if(!data)return;
    const auto position=local(value("lat"),value("lon"),data->lat,data->lon);
    const double heading=route_heading_deg();
    const double speed=route_ground_speed_mps();
    const auto draft=make_route_plan(*data,route_query,position,false,true,heading,speed,route_minimum_class);
    if(!draft) {
        taxi_message={draft.error,draft.error_chinese};return;
    }
    if(!bind_taxi_controls()) {
        taxi_message={"Taxi controls unavailable or already in use.","自动滑行操纵接口不可用或已被占用。"};return;
    }
    if(taxi_tiller_off_center()) {
        taxi_message={"Center the tiller before auto taxi.","启动自动滑行前，请将前轮转向手轮回中。"};return;
    }
    bool running=false;
    for(int i=0;i<taxi_refs.engine_count;++i)running|=taxi_refs.running.get(i)>0;
    const bool parked=taxi_parking_brake_set();
    const bool rolling=speed>.15;
    if(speed>AutoTaxi::straight_limit) {
        taxi_message={"Slow to 30 kt or less to engage auto taxi.","请减速至 30 kt 以内再接入自动滑行。"};return;
    }
    if(rolling&&parked) {
        taxi_message={"Parking brake set while moving.","滑行中驻车刹车已设置，无法接入。"};return;
    }
    if(!taxi_data_valid()||!running||!taxi_levers_within(rolling?BtvTaxiHandoff::lever_limit:taxi_idle_lever_limit)||taxi_pilot_braking()||
       (!parked&&(taxi_refs.left_brake.get()>.05||taxi_refs.right_brake.get()>.05))) {
        taxi_message={"Check sim speed, engines, thrust levers and brakes.",
            "请检查模拟速度、发动机、油门杆及刹车踏板。"};return;
    }
    const auto n1=taxi_peak_n1();
    if(!n1) {
        taxi_message={"Engine N1 unavailable. Auto taxi cannot start.","无法读取发动机 N1，自动滑行无法启动。"};return;
    }
    if(*n1>=TaxiN1Governor::limit) {
        taxi_message={"Wait until engine N1 is below 35%.","请等待发动机 N1 低于 35%。"};return;
    }
    const bool painted=draft.painted_points.size()>1;
    const auto release_parking=parked?XPLMFindCommand(taxi_refs.toliss?"toliss_airbus/park_brake_release":
        taxi_refs.zibo?"laminar/B738/push_button/park_brake_on_off":"sim/flight_controls/park_brake_release"):nullptr;
    if(parked&&!release_parking) {
        taxi_message={"Parking brake release command unavailable.","驻车刹车解除指令不可用。"};return;
    }
    const auto capture=capture_auto_taxi_route(*data,draft,position,heading,rolling?speed:0);
    if(!capture) {
        taxi_message={"No forward join. Slow down or move closer to the centerline.","无法向前接入路线，请减速或靠近中线。"};return;
    }
    const auto& track=capture->track;
    const auto capture_end=capture->metres;
    const auto direction=track[1]-track[0];
    const double alignment=std::remainder(std::atan2(direction.x,direction.y)*180/pi-heading,360.0);
    AutoTaxi controller;
    const auto merge_speed=std::clamp(speed+.5*kt,4*kt,AutoTaxi::straight_limit);
    const bool sampled=draft.follows_markings||(rolling&&capture_end>0);
    if(std::abs(alignment)>70||!controller.arm(track,position,speed,sampled,capture_end,painted,merge_speed)) {
        taxi_message={"Align with the route and check for tight reversals.",
            "请对准路线方向，并检查前方是否含急掉头。"};return;
    }
    if(!painted&&!controller.track_on_pavement([&](Vec2 p){return on_airport_pavement(*data,p);})) {
        taxi_message={"The remaining taxi route leaves the pavement.","剩余滑行路线超出道面。"};return;
    }
    auto_taxi=std::move(controller);
    taxi_refs.airport_data=std::move(data);
    acquire_auto_taxi(*n1,release_parking,rolling);
}
void update_auto_taxi(double elapsed) {
    if(!taxi_active())return;
    if(taxi_pilot_braking()) {
        cancel_auto_taxi_for_brake(false);return;
    }
    // ToLiss cockpit tiller indications can follow our override while we steer.
    if(taxi_pilot_tiller_axis()) {
        cancel_auto_taxi_for_steering();return;
    }
    if(taxi_refs.parking_release_time<=0&&taxi_parking_brake_set()) {
        cancel_auto_taxi_for_brake(true);return;
    }
    const bool levers_idle=taxi_levers_within(taxi_idle_lever_limit);
    // Allow the levers to return to idle after a rolling handoff. Once there,
    // forward lever movement again counts as a manual takeover.
    if(levers_idle)taxi_refs.waiting_for_idle=false;
    const bool levers_valid=levers_idle||(taxi_refs.waiting_for_idle&&taxi_levers_within(BtvTaxiHandoff::lever_limit));
    const bool controls_valid=taxi_data_valid()&&(!levers_valid||check_taxi_control(true));
    if(!controls_valid||!levers_valid) {
        if(taxi_refs.zibo) {
            std::ostringstream detail;
            detail<<"Auto taxi Zibo disconnect: position="<<taxi_position_ready()
                  <<" ground="<<value("ground",taxi_refs.gear)<<" speed="<<value("speed")
                  <<" heading="<<value("psi")<<" yaw_rate="<<taxi_refs.yaw_rate.get()
                  <<" wheel="<<taxi_refs.steer_actual.get(taxi_refs.gear)
                  <<" paused="<<value("paused")<<" replay="<<taxi_refs.replay.get()
                  <<" time_scale="<<taxi_refs.time_scale.get()
                  <<" Zibo overrides="<<taxi_refs.steer_override.get()<<','<<taxi_refs.brake_override.get()<<','<<taxi_refs.throttle_override.get()
                  <<" X-Plane overrides="<<taxi_refs.zibo_sim_overrides[0].get()<<','<<taxi_refs.zibo_sim_overrides[1].get()<<','
                  <<taxi_refs.zibo_sim_overrides[2].get()<<" thrust levers=";
            for(int i=0;i<taxi_refs.engine_count;++i)detail<<' '<<taxi_refs.lever.get(i);
            log(detail.str());
        }
        release_auto_taxi();
        taxi_message=controls_valid?RouteMessage{"Thrust lever moved. Auto taxi off.","检测到油门杆离开慢车，自动滑行已退出。"}:
            RouteMessage{"Auto taxi disengaged. Take control.","自动滑行已退出，请接管。"};
        return;
    }
    const auto n1=taxi_peak_n1();
    if(taxi_refs.parking_release_time>0) {
        const bool parked=taxi_parking_brake_set();
        if(taxi_refs.zibo||taxi_refs.magknight)write_taxi_controls({0,0,1,0},elapsed);
        if(!parked)taxi_refs.parking_release_time=0;
        else taxi_refs.parking_release_time-=std::max(0.0,elapsed);
        if(parked&&taxi_refs.parking_release_time<=0) {
            release_auto_taxi();
            taxi_message={"Parking brake did not release. Auto taxi off.","驻车刹车未解除，自动滑行已关闭。"};
        }
        return;
    }
    const auto* taxi_airport=taxi_refs.airport_data.get();
    if(auto_taxi.state==AutoTaxi::State::driving) {
        if(!n1||*n1>=TaxiN1Governor::limit) {
            taxi_refs.n1_fault=n1?RouteMessage{"N1 reached 35%.","N1 已达 35%。"}:
                RouteMessage{"Engine N1 unavailable.","发动机 N1 数据不可用。"};
            auto_taxi.stop(true);
        } else if(!taxi_airport)auto_taxi.stop(true);
    }
    const auto position=taxi_airport?local(value("lat"),value("lon"),taxi_airport->lat,taxi_airport->lon):Vec2{};
    auto control=auto_taxi.update(position,value("psi"),taxi_refs.yaw_rate.get(),value("speed"),elapsed,taxi_refs.wheelbase,taxi_refs.max_steering,config.route_speed_kt*kt);
    control.throttle=n1?taxi_refs.n1_governor.constrain(control.throttle,*n1,elapsed):0;
    write_taxi_controls(control,elapsed);
    if(!taxi_refs.n1_fault.english.empty()) {
        const bool holding=auto_taxi.state==AutoTaxi::State::holding;
        taxi_message={taxi_refs.n1_fault.english+(holding?" Brakes held.":" Braking."),
            taxi_refs.n1_fault.chinese+(holding?"刹车保持。":"正在制动。")};return;
    }
    switch(auto_taxi.state) {
        case AutoTaxi::State::driving: {
            const auto speed=std::to_string(static_cast<int>(std::lround(value("speed")/kt)));
            const auto target=std::to_string(static_cast<int>(std::lround(control.target/kt)));
            const auto n1_status=" / N1 "+std::to_string(static_cast<int>(std::lround(*n1)))+"%";
            taxi_message={(auto_taxi.joining()?"Joining taxiway / ":"Auto taxi / ")+speed+" kt / target "+target+" kt"+n1_status,
                (auto_taxi.joining()?"接入滑行道 / 地速 ":"自动滑行 / 地速 ")+speed+" kt / 目标 "+target+" kt"+n1_status};break;
        }
        case AutoTaxi::State::stopping:
            taxi_message={"Auto taxi braking.","自动滑行正在制动。"};break;
        case AutoTaxi::State::holding:
            taxi_message=auto_taxi.fault?RouteMessage{"Auto taxi interrupted. Brakes held.","自动滑行已中止，刹车保持。"}:
                RouteMessage{"Stopped. Brakes held.","飞机已停稳，刹车保持。"};break;
        case AutoTaxi::State::off: break;
    }
}
double route_text_width(size_t first,size_t last) {
    const auto s=route_query.substr(first,last-first);
    return map_text&&map_font.ready()&&map_font.texture()?map_text_width(s,16):
        XPLMMeasureString(xplmFont_Basic,s.data(),static_cast<int>(s.size()));
}
void route_scroll_to_caret() {
    route_caret=std::min(route_caret,route_query.size());
    route_anchor=std::min(route_anchor,route_query.size());
    route_first=std::min(route_first,route_caret);
    const double width=route_field.r-route_field.l-18;
    while(route_first<route_caret&&route_text_width(route_first,route_caret)>width)++route_first;
    while(route_first>0&&route_text_width(route_first-1,route_query.size())<=width)--route_first;
}
size_t route_position_at(double x) {
    const double offset=x-route_field.l-8;
    if(offset<=0)return route_first;
    for(size_t i=route_first;i<route_query.size();++i)
        if(offset<(route_text_width(route_first,i)+route_text_width(route_first,i+1))*.5)return i;
    return route_query.size();
}
bool route_erase_selection() {
    if(route_caret==route_anchor)return false;
    const auto first=std::min(route_caret,route_anchor),last=std::max(route_caret,route_anchor);
    route_query.erase(first,last-first);route_caret=route_anchor=first;return true;
}
void clear_route_plan(bool cancel_pending=true) {
    route_plan={};route_quads.clear();
    if(cancel_pending){route_pending_icao.clear();route_pending_query.clear();}
}
void disarm_btv_taxi() {
    if(btv_handoff)disengage_btv({"Auto taxi handoff canceled.","已取消自动滑行交接。"},true);
    btv_form.auto_taxi_armed=false;
    btv_form.exit_track.clear();
}
void prepare_btv_taxi() {
    if(!btv_form.auto_taxi_armed||!btv_form.target)return;
    const auto& data=*btv_form.airport_data;
    const auto draft=make_route_plan(data,route_query,std::nullopt,false,false,std::nullopt,std::nullopt,route_minimum_class);
    if(!btv_taxi_route_matches(draft,btv_form.fields)) {
        disarm_btv_taxi();
        btv_form.error=!draft.error.empty()?RouteMessage{draft.error,draft.error_chinese}:
            RouteMessage{"Auto taxi disarmed. Check the taxi route text.","自动滑行已解除预位，请检查输入的滑行路线。"};
        return;
    }
    btv_form.exit_track=btv_exit_track(data,draft,btv_form.runway,*btv_form.target);
    if(btv_form.exit_track.empty()) {
        disarm_btv_taxi();
        btv_form.error={"Auto taxi disarmed. No painted exit join.","自动滑行已解除预位，出口黄线无法接入。"};
    }
}
void update_route_title() {
    if(!route_window)return;
    const std::string title=(chinese_menu()?"ToLiss OANS - 滑行路线规划 [":"ToLiss OANS - Route Plan [")+
        (airport?airport->icao:"----")+"]";
    if(route_window_title!=title) {
        XPLMSetWindowTitle(route_window,title.c_str());route_window_title=title;
    }
}
unsigned popup_mouse_buttons() {
#ifdef _WIN32
    return ((GetAsyncKeyState(VK_LBUTTON)&0x8000)?1u:0u) |
           ((GetAsyncKeyState(VK_RBUTTON)&0x8000)?2u:0u) |
           ((GetAsyncKeyState(VK_MBUTTON)&0x8000)?4u:0u);
#else
    return pressed_mouse_buttons();
#endif
}
unsigned popup_edit_buttons=0;
void blur_btv_field();
void finish_speed_edit() {
    if(!speed_focused)return;
    // Only up to two ASCII digits can enter this field.
    if(!route_speed_edit.empty()) {
        const int value=std::stoi(route_speed_edit);
        if(value>=5&&value<=30&&value!=config.route_speed_kt) {
            if(save_config_setting("route_speed_kt","route_speed_kt="+std::to_string(value)+"\n"))
                config.route_speed_kt=value;
            else {
                log("Could not save route_speed_kt setting");
                route_message={"Cannot save speed. Check config.ini permissions.","限速未更改，请检查 config.ini 写入权限。"};
            }
        }
    }
    speed_focused=false;
}
void blur_route_field() {
    finish_speed_edit();
    route_focused=route_dragging=false;
    route_anchor=route_caret;
    if(route_window&&XPLMHasKeyboardFocus(route_window))XPLMTakeKeyboardFocus(nullptr);
}
void close_route_plan() {
    blur_route_field();
    if(auto_taxi.state==AutoTaxi::State::driving){auto_taxi.stop();return;}
    if(auto_taxi.state==AutoTaxi::State::stopping)return;
    if(taxi_active())release_auto_taxi();
    if(route_window)XPLMSetWindowIsVisible(route_window,0);
}
void activate_route_plan(const std::string& query) {
    if(!aircraft_ok)return;
    std::optional<Vec2> position;
    if(aircraft_position_ready())position=local(value("lat"),value("lon"),airport->lat,airport->lon);
    auto candidate=make_route_plan(*airport,query,position,false,false,route_heading_deg(),route_ground_speed_mps(),route_minimum_class);
    if(!candidate) {
        route_message={std::move(candidate.error),std::move(candidate.error_chinese)};
        if(route_plan) {
            route_message.english+=" Previous route kept.";
            route_message.chinese+="已保留原路线。";
        }
        return;
    }
    route_plan=std::move(candidate);route_quads=route_ribbon(route_plan.points);
    const auto summary=airport->icao+" / "+std::to_string(int(route_plan.metres+.5));
    route_message={"ACTIVE "+summary+" m","已应用 "+summary+" 米"};
    if(route_plan.follows_markings) {
        route_message.english+=" / Centerline matched";
        route_message.chinese+=" / 已匹配中心线";
    }
    log("Route plan "+airport->icao+": "+query+" ("+std::to_string(int(route_plan.metres)) +" m); stands="+route_plan.start_stand+" -> "+route_plan.end_stand);
}
void apply_route_plan() {
    route_pending_icao.clear();route_pending_query.clear();
    const auto parsed=parse_route_input(route_query);
    if(!parsed.error.empty()){route_message={parsed.error,parsed.error_chinese};return;}
    if(!parsed.icao.empty()&&(!airport||airport->icao!=parsed.icao||airport_map_loading)) {
        if(!index_ready){route_message={"Airport index is loading. Try again shortly.","正在加载机场索引，请稍后重试。"};return;}
        const auto entry=find_airport(active_airport_index().entries(),parsed.icao);
        if(!entry){route_message={"Airport not found: "+parsed.icao,"找不到机场："+parsed.icao};return;}
        manual_airport=true;airport_position_pending=false;
        request_airport(*entry);route_pending_icao=parsed.icao;route_pending_query=route_query;
        route_message={"LOADING "+parsed.icao+" / route will apply automatically.",
            "正在加载 "+parsed.icao+"，完成后将自动应用路线。"};return;
    }
    if(!airport||airport_map_loading){route_message={"Wait for an airport map or include [ICAO].",
        "请等待机场地图加载，或在路线中加入 [ICAO]。"};return;}
    activate_route_plan(route_query);
}
void fill_route_gaps() {
    const auto parsed=parse_route_input(route_query);
    if(!parsed.error.empty()){route_message={parsed.error,parsed.error_chinese};return;}
    const auto tokens=route_tokens(parsed.path);
    if(std::find(tokens.begin(),tokens.end(),"...")==tokens.end()) {
        route_message={"Put ... between route items to plan the missing path.",
            "请在路线项目之间输入 ...，再规划缺少的路径。"};return;
    }
    const bool position_ready=taxi_position_ready();
    if(parsed.icao.empty()&&!airport&&!position_ready) {
        route_message={"Select an airport or include [ICAO].","请选择机场，或输入 [ICAO]。"};return;
    }
    const auto data=parsed.icao.empty()&&airport?airport:route_airport(parsed.icao,route_message);
    if(!data)return;
    std::optional<Vec2> position;
    if(position_ready)position=local(value("lat"),value("lon"),data->lat,data->lon);
    const auto heading=route_heading_deg();
    const auto speed=route_ground_speed_mps();
    auto planned=make_route_plan(*data,route_query,position,true,false,heading,speed,route_minimum_class);
    if(!planned.error.empty()) {route_message={planned.error,planned.error_chinese};return;}
    const auto filled=make_route_plan(*data,planned.expanded_input,position,false,false,heading,speed,route_minimum_class);
    if(!filled) {
        route_message={"Could not fill in a usable taxi route. Check the route items.",
            "无法补全可用的滑行路线，请检查路线项目。"};return;
    }
    route_query=std::move(planned.expanded_input);
    route_caret=route_anchor=route_query.size();
    route_first=0;
    route_scroll_to_caret();
    route_pending_icao.clear();route_pending_query.clear();
    disarm_btv_taxi();
    route_message={"Route planned and filled in.","规划完成，已填入完整路线。"};
}
void open_route_plan() {
    if(!route_window)return;
    blur_route_field();
    blur_btv_field();
    update_route_title();
    XPLMSetWindowIsVisible(route_window,1);
    XPLMBringWindowToFront(route_window);
}
#ifdef FALCON_EASY
#include "../experiments/easy/falcon/live.inc"
#elif defined(FALCON_G3000)
#include "../experiments/g3000/falcon/live.inc"
#endif
void route_draw(XPLMWindowID w,void*) {
    update_route_title();
    DrawingState drawing_state(graphics,restore_graphics);
    int l,t,r,b;XPLMGetWindowGeometry(w,&l,&t,&r,&b);
    const float bg[]={.035f,.05f,.065f},fill[]={.08f,.1f,.12f};rect(l,b,r,t,bg);
    const bool chinese=chinese_menu();
    auto label=[&](int x,int y,const std::string& value,const float* color,int width,int size) {
        if(value.empty())return;
        if(!chinese) {
            text(x,y,value,color,width,size);
            return;
        }
        // The simulator's proportional UI font supports Chinese. The B612
        // atlas used for the map and ASCII route input only covers ASCII.
        auto shown=value;
        auto measure=[](const std::string& s){return XPLMMeasureString(xplmFont_Proportional,s.c_str(),static_cast<int>(s.size()));};
        if(measure(shown)>width) {
            const auto available=width-measure("...");
            size_t end=shown.size();
            do {
                do {--end;} while(end&&(static_cast<unsigned char>(shown[end])&0xc0)==0x80);
                shown.resize(end);
            } while(end&&measure(shown)>available);
            shown+="...";
        }
        float rgb[]={color[0],color[1],color[2]};
        XPLMDrawString(rgb,x,y,shown.c_str(),nullptr,xplmFont_Proportional);
    };
    auto control=[&](Box box,const float* border) {
        rect(l+box.l,b+box.b,l+box.r,b+box.t,border);
        rect(l+box.l+1,b+box.b+1,l+box.r-1,b+box.t-1,fill);
    };
    const float active_text[]={1,.3f,.3f};
    const float disabled_text[]={.45f,.48f,.52f};
    auto button=[&](Box box,const std::string& caption,bool active,bool available=true) {
        const float* color=available?white:disabled_text;
        control(box,color);
        label(l+int(box.l)+8,b+int(box.b)+11,caption,active?active_text:color,int(box.r-box.l)-16,16);
    };
    label(l+416,b+155,chinese?"直线限速 5-30 kt":"Max 5-30 kt",white,132,15);
    control(route_speed_field,speed_focused?cyan:white);
    const auto speed_text=speed_focused?route_speed_edit:std::to_string(config.route_speed_kt);
    text(l+562,b+155,speed_text+(speed_focused&&!speed_replace?"|":""),speed_focused?cyan:white,50,16,false);
    control(route_field,route_focused?cyan:white);
    route_scroll_to_caret();
    size_t last=route_first;
    while(last<route_query.size()&&route_text_width(route_first,last+1)<=route_field.r-route_field.l-18)++last;
    const double x=l+route_field.l+8,y=b+route_field.b+11;
    if(route_focused&&route_caret!=route_anchor) {
        const auto first_selected=std::max(route_first,std::min(route_caret,route_anchor));
        const auto last_selected=std::min(last,std::max(route_caret,route_anchor));
        const float selection[]={.08f,.32f,.45f};
        if(first_selected<last_selected)
            rect(x+route_text_width(route_first,first_selected),y-3,x+route_text_width(route_first,last_selected),y+18,selection);
    }
    text(x,y,route_query.substr(route_first,last-route_first),white,route_field.r-route_field.l-16,16,false);
    if(route_focused) {
        const double caret_x=x+route_text_width(route_first,route_caret);
        line({caret_x,y-2},{caret_x,y+17},cyan);
    }
    const bool auto_taxi_active=taxi_active();
#ifdef FALCON_G3000
    button(route_nd,chinese?"清空中屏路线":"Clear 3D route",bool(taxi3d::plan),!route_query.empty());
#else
    const bool nd_active=aircraft_ok&&route_plan;
    button(route_nd,nd_active?(chinese?"关闭 ND 路线":"Stop show"):
        (chinese?"显示在 ND":"Show on ND"),nd_active,aircraft_ok);
#endif
    button(route_plan_button,chinese?"规划":"Plan",false);
    button(route_auto_taxi,auto_taxi_active?(chinese?"停止自动滑行":"Stop taxi"):(chinese?"自动滑行":"Auto taxi"),auto_taxi_active);
    int footer_y=b+68;
    auto footer=[&](const std::string& message,const float* color) {
        if(message.empty())return;
        label(l+20,footer_y,message,color,600,14);
        footer_y-=16;
    };
    footer(route_message.text(chinese),route_plan?green:amber);
    footer(taxi_message.text(chinese),auto_taxi_active?cyan:amber);
    footer(chinese?"支持常见分隔符，如 空格 - ,。通过ppos表示当前位置":
        "Separators: space, - and comma. ppos = current position.",white);
#ifdef FALCON_G3000
    footer(chinese?"有效路线自动显示在中屏，无需点击自动滑行。":"Valid routes appear automatically on the center MDU.",cyan);
#else
    footer(chinese?"- 显示在 ND，如: [ZUCK] rw02l,b8-b a7 407":
        "- Show on ND: [ZUCK] rw02l,b8-b a7 407",aircraft_ok?cyan:disabled_text);
#endif
    if(auto_taxi.state==AutoTaxi::State::holding)
        footer(chinese?"再次点击停止自动滑行可解除刹车。":"Click Stop taxi again to release brakes.",cyan);
    else
        footer(chinese?"- 规划，如: [ZUCK] ppos ... rw20l":"- Plan: [ZUCK] ppos ... rw20l",cyan);
}
void route_key_input(XPLMWindowID w,char key,XPLMKeyFlags flags,char virtual_key,void*,int losing) {
    if(losing){finish_speed_edit();route_focused=route_dragging=false;route_anchor=route_caret;return;}
    if(!enabled||!XPLMGetWindowIsVisible(w)||(flags&xplm_UpFlag))return;
    // XPLM repeats carry neither Down nor Up. Only repeat deletion in the route field.
    const bool deleting=key==8||virtual_key==XPLM_VK_DELETE;
    if(!(flags&xplm_DownFlag)&&(speed_focused||!deleting))return;
    if(speed_focused) {
        if(key==27){speed_focused=false;blur_route_field();}
        else if(key==13)blur_route_field();
        else if(key==8||virtual_key==XPLM_VK_DELETE) {
            if(speed_replace)route_speed_edit.clear();
            else if(!route_speed_edit.empty())route_speed_edit.pop_back();
            speed_replace=false;
        } else if(key>='0'&&key<='9') {
            if(speed_replace)route_speed_edit.clear();
            speed_replace=false;
            if(route_speed_edit.size()<2)route_speed_edit+=key;
        }
        return;
    }
    if(!route_focused)return;
    if(key==27){close_route_plan();return;}
    auto append=[&](const std::string& text) {
        bool changed=route_erase_selection();
        for(unsigned char c:text)if(c>=32&&c<127&&route_query.size()<512) {
            route_query.insert(route_caret,1,char(c));++route_caret;changed=true;
        }
        if(changed)disarm_btv_taxi();
        route_anchor=route_caret;route_scroll_to_caret();
    };
    const bool shift=(flags&xplm_ShiftFlag)!=0;
    if(virtual_key==XPLM_VK_LEFT||virtual_key==XPLM_VK_RIGHT||virtual_key==XPLM_VK_HOME||virtual_key==XPLM_VK_END) {
        if(virtual_key==XPLM_VK_HOME)route_caret=0;
        else if(virtual_key==XPLM_VK_END)route_caret=route_query.size();
        else if(!shift&&route_caret!=route_anchor)
            route_caret=virtual_key==XPLM_VK_LEFT?std::min(route_caret,route_anchor):std::max(route_caret,route_anchor);
        else if(virtual_key==XPLM_VK_LEFT&&route_caret>0)--route_caret;
        else if(virtual_key==XPLM_VK_RIGHT&&route_caret<route_query.size())++route_caret;
        if(!shift)route_anchor=route_caret;
        route_scroll_to_caret();return;
    }
    if(flags&xplm_ControlFlag) {
        if(virtual_key==XPLM_VK_A){route_anchor=0;route_caret=route_query.size();route_scroll_to_caret();return;}
        if(virtual_key==XPLM_VK_V) {
#ifdef _WIN32
            if(OpenClipboard(nullptr)) {
                if(auto data=GetClipboardData(CF_UNICODETEXT))if(auto p=static_cast<const wchar_t*>(GlobalLock(data))) {
                    std::string pasted;for(size_t i=0;p[i]&&pasted.size()<512;++i) {
                        if(p[i]==0xff0c||p[i]==0x3001)pasted+=',';
                        else if(p[i]==0x2013||p[i]==0x2014)pasted+='-';
                        else if(p[i]<128)pasted+=char(p[i]);
                    }
                    GlobalUnlock(data);append(pasted);
                }
                CloseClipboard();
            }
#else
            append(clipboard_text());
#endif
        }
        return;
    }
    if(deleting) {
        const auto previous_size=route_query.size();
        if(!route_erase_selection()) {
            if(key==8&&route_caret>0)route_query.erase(--route_caret,1);
            else if(virtual_key==XPLM_VK_DELETE&&route_caret<route_query.size())route_query.erase(route_caret,1);
        }
        if(route_query.size()!=previous_size)disarm_btv_taxi();
        route_anchor=route_caret;route_scroll_to_caret();return;
    }
    if(key>=32&&key<127)append(std::string(1,key));
}
int route_click(XPLMWindowID w,int x,int y,XPLMMouseStatus action,void*) {
    if(!enabled)return 1;
    int l,t,r,b;XPLMGetWindowGeometry(w,&l,&t,&r,&b);Vec2 p{double(x-l),double(y-b)};
    if(action!=xplm_MouseDown) {
        if(route_dragging) {
            if(p.x<route_field.l+8&&route_first>0)--route_first;
            else if(p.x>route_field.r-8&&route_caret<route_query.size())++route_first;
            route_caret=route_position_at(std::clamp(p.x,route_field.l+8,route_field.r-8));
            route_scroll_to_caret();
        }
        if(action==xplm_MouseUp) {
            route_dragging=false;
            if(route_focused)popup_edit_buttons=popup_mouse_buttons();
        }
        return 1;
    }
    if(route_speed_field.contains(p)) {
        if(input_owner>=0)release_input();
        blur_btv_field();
        XPLMTakeKeyboardFocus(w);
        popup_edit_buttons=popup_mouse_buttons();
        route_focused=route_dragging=false;
        route_speed_edit=std::to_string(config.route_speed_kt);
        speed_focused=speed_replace=true;
    } else if(route_field.contains(p)) {
        finish_speed_edit();
        if(input_owner>=0)release_input();
        XPLMTakeKeyboardFocus(w);
        popup_edit_buttons=popup_mouse_buttons();
        route_focused=route_dragging=true;
        route_caret=route_anchor=route_position_at(p.x);
        route_scroll_to_caret();
    } else {
        blur_route_field();
        blur_btv_field();
#ifdef FALCON_G3000
        if(route_nd.contains(p)&&!route_query.empty()){
            disarm_btv_taxi();route_query.clear();route_caret=route_anchor=route_first=0;
            route_message={};taxi3d::reset_route();
        }
#else
        if(aircraft_ok&&route_nd.contains(p)) {
            if(route_plan) {
                clear_route_plan();
                route_message={"Route hidden from ND.","已在 ND 上隐藏路线。"};
            } else apply_route_plan();
        }
#endif
        if(route_plan_button.contains(p))fill_route_gaps();
        if(route_auto_taxi.contains(p))toggle_auto_taxi();
    }
    return 1;
}
constexpr std::array<Box,3> btv_fields{{{188,182,420,214},{188,134,420,166},{188,86,420,118}}};
constexpr Box btv_arm_button{20,16,156,50},btv_taxi_arm_button{164,16,320,50},btv_close_button{328,16,420,50};

void blur_btv_field() {
    btv_form.focused=btv_form.replace=false;
    if(btv_window&&XPLMHasKeyboardFocus(btv_window))XPLMTakeKeyboardFocus(nullptr);
}
void update_popup_edit_focus() {
    if(!route_focused&&!speed_focused&&!btv_form.focused)return;
    const unsigned buttons=popup_mouse_buttons();
    // XPLM only delivers mouse callbacks inside our windows. An unhandled press
    // belongs to the simulator, the window decoration or another application.
    const bool other_click=(buttons&~popup_edit_buttons)!=0;
    popup_edit_buttons=buttons;
    if((route_focused||speed_focused)&&(other_click||!XPLMGetWindowIsVisible(route_window)))blur_route_field();
    if(btv_form.focused&&(other_click||!XPLMGetWindowIsVisible(btv_window)))blur_btv_field();
}
int popup_right_click(XPLMWindowID,int,int,XPLMMouseStatus action,void*) {
    if(action==xplm_MouseDown) {
        blur_route_field();
        blur_btv_field();
    }
    return 1;
}
void close_btv_window() {
    blur_btv_field();
    if(btv_window)XPLMSetWindowIsVisible(btv_window,0);
}
void focus_btv_field(size_t field) {
    btv_form.selected=field;
    btv_form.replace=false;
    if(input_owner>=0)release_input();
    XPLMTakeKeyboardFocus(btv_window);
    btv_form.focused=true;
}
void open_btv_window() {
    if(!btv_window)return;
    blur_route_field();
    blur_btv_field();
    XPLMSetWindowIsVisible(btv_window,1);
    XPLMBringWindowToFront(btv_window);
}
void resolve_btv_target(const std::shared_ptr<const Airport>& airport_data) {
    const auto& data=*airport_data;
    const auto runway=std::find_if(data.runways.begin(),data.runways.end(),[&](const auto& end) {
        return end.name==btv_form.fields[1];
    });
    if(runway==data.runways.end()) {
        btv_form.error={"Runway not found at this airport.","该机场没有这条跑道。"};
        return;
    }
    const auto result=btv_exit_target(data,*runway,btv_form.fields[2]);
    switch(result.match) {
        case BtvExitMatch::found:
            if(!bind_btv_controls()||!aircraft_position_ready()) {
                disengage_btv({"ToLiss brake or flight data unavailable.","ToLiss 刹车接口或飞行数据不可用。"});return;
            }
            if(!btv_brakes_available()||btv_manual_braking()) {
                disengage_btv({"Release brakes and set autobrake OFF.","请松开刹车并关闭机模自动刹车。"});return;
            }
            if(btv_refs.replay.get()!=0||btv_refs.time_scale.get()!=1||btv_go_around(false)||
               value("ground",0)>0||value("ground",1)>0||value("ground",2)>0) {
                disengage_btv({"Arm BTV in the air at normal sim speed.","请在空中以正常模拟速度预位 BTV。"});return;
            }
            btv_form.runway=*runway;btv_form.airport_origin={data.lat,data.lon};btv_form.rollout={};
            btv_form.airport_data=airport_data;
            btv_form.target=result.target;
            prepare_btv_taxi();
            log("BTV armed: "+data.icao+" "+runway->name+" "+btv_form.fields[2]+"; target station "+
                std::to_string(result.target.station)+" m");
            break;
        case BtvExitMatch::missing:btv_form.error={"Exit not found for this runway direction.","该跑道方向找不到这个出口。"};break;
        case BtvExitMatch::ambiguous:btv_form.error={"Multiple exits share this taxiway name.","该滑行道名称对应多个出口。"};break;
    }
}
void collect_btv_airport() {
    decltype(pending_btv_airport) result;
    {
        std::lock_guard<std::mutex> lock(db_mutex);
        result=std::move(pending_btv_airport);
        pending_btv_airport.reset();
    }
    if(!result||result->first!=btv_request_id)return;
    btv_form.loading=false;
    if(result->second)resolve_btv_target(result->second);
    else btv_form.error={"Could not read airport scenery.","无法读取机场地景。"};
}
void toggle_btv_arm() {
    btv_form.error={};
    btv_form.complete=false;
    if(btv_form.target||btv_form.loading||btv_handoff) {disengage_btv();return;}
    const auto& [icao,runway,exit]=btv_form.fields;
    const auto runway_number=std::string_view(runway).substr(0,2);
    if(icao.size()!=4) {
        btv_form.error={"Enter a four-character airport ICAO code.","请输入四位机场 ICAO 代码。"};
    } else if(runway.size()<2||runway[0]<'0'||runway[0]>'9'||runway[1]<'0'||runway[1]>'9'||
              runway_number<"01"||runway_number>"36"||
              (runway.size()==3&&std::string_view("LCR").find(runway[2])==std::string_view::npos)) {
        btv_form.error={"Enter a runway from 01 to 36, e.g. 02L.","请输入 01 至 36 的跑道号，例如 02L。"};
    } else if(exit.empty()) {
        btv_form.error={"Enter an exit taxiway.","请输入退出滑行道。"};
    } else if(airport&&airport->icao==icao) {
        resolve_btv_target(airport);
    } else {
        if(!index_ready)btv_form.error={"Airport index is loading. Try again shortly.","正在加载机场索引，请稍后重试。"};
        else if(auto entry=find_airport(unfiltered_airport_index.entries(),icao)) {
            std::lock_guard<std::mutex> lock(db_mutex);
            btv_airport_request.emplace(++btv_request_id,std::move(*entry));
            btv_form.loading=true;
            db_cv.notify_one();
        } else btv_form.error={"Airport not found.","找不到机场。"};
    }
}
void toggle_btv_taxi_arm() {
    btv_form.error={};
    btv_form.complete=false;
    if(btv_form.auto_taxi_armed||btv_handoff) {disarm_btv_taxi();return;}
    if(!btv_taxi_input_matches(route_query,btv_form.fields)) {
        btv_form.error={"Enter a taxi route matching the airport, runway and exit.","请输入机场、跑道及出口一致的滑行路线。"};
    } else if(!btv_form.target&&(value("ground",0)>0||value("ground",1)>0||value("ground",2)>0)) {
        btv_form.error={"Arm the BTV handoff before landing.","请在落地前为 BTV 交接预位。"};
    } else {
        btv_form.auto_taxi_armed=true;
        prepare_btv_taxi();
    }
}
void btv_draw(XPLMWindowID w,void*) {
    DrawingState drawing_state(graphics,restore_graphics);
    int l,t,r,b;XPLMGetWindowGeometry(w,&l,&t,&r,&b);
    const float bg[]={.035f,.05f,.065f},fill[]={.08f,.1f,.12f},selection[]={.08f,.32f,.45f};
    rect(l,b,r,t,bg);
    const bool chinese=chinese_menu();
    auto label=[&](int x,int y,const char* caption,const float* color) {
        float rgb[]={color[0],color[1],color[2]};
        XPLMDrawString(rgb,l+x,b+y,caption,nullptr,xplmFont_Proportional);
    };
    auto control=[&](Box box,const char* caption,const float* color,bool selected=false) {
        rect(l+box.l,b+box.b,l+box.r,b+box.t,color);
        rect(l+box.l+1,b+box.b+1,l+box.r-1,b+box.t-1,selected?selection:fill);
        label(int(box.l)+8,int(box.b)+11,caption,color);
    };
    const char* labels[]={chinese?"机场 ICAO":"Airport ICAO",chinese?"进近跑道":"Approach runway",
                          chinese?"退出滑行道":"Exit taxiway"};
    for(size_t i=0;i<btv_fields.size();++i) {
        const auto& box=btv_fields[i];
        const bool focused=btv_form.focused&&btv_form.selected==i;
        const bool selected=focused&&btv_form.replace;
        const auto caption=btv_form.fields[i]+(focused&&!selected?" |":"");
        label(20,int(box.b)+11,labels[i],white);
        control(box,caption.c_str(),focused?cyan:white,selected);
    }
    const bool armed=btv_form.target.has_value();
    const char* arm_label=armed?(chinese?"解除 BTV 预位":"Disarm BTV"):
        btv_form.loading?(chinese?"取消预位":"Cancel"):(chinese?"BTV 预位":"Arm BTV");
    control(btv_arm_button,arm_label,armed?green:white);
    const char* taxi_arm_label=btv_handoff?(chinese?"取消交接":"Cancel Handoff"):
        btv_form.auto_taxi_armed?(chinese?"解除自动滑行预位":"Disarm Auto Taxi"):(chinese?"自动滑行预位":"Arm Auto Taxi");
    control(btv_taxi_arm_button,taxi_arm_label,btv_handoff?amber:btv_form.auto_taxi_armed?green:white);
    control(btv_close_button,chinese?"关闭":"Close",white);
    const auto& error=btv_form.error.text(chinese);
    if(btv_handoff)label(20,64,chinese?"等待交接  10 秒内连续满足条件 2 秒":"Waiting for handoff  /  2 s clear within 10 s",cyan);
    else if(!error.empty())label(20,64,error.c_str(),btv_form.complete?green:amber);
    else if(btv_form.loading)label(20,64,chinese?"正在查找跑道出口…":"Finding runway exit…",cyan);
    else if(btv_form.waiting_for_position)label(20,64,chinese?"BTV 已预位，等待机载位置恢复":"BTV armed. Waiting for aircraft position.",amber);
    else if(armed) {
        const auto speed=std::to_string(btv_exit_speed_knots),lead=std::to_string(btv_exit_lead_metres);
        const bool braking=btv_form.rollout.state==BtvRollout::State::braking;
        const std::string phase=braking?(chinese?"制动中":"Braking"):(chinese?"已预位":"Armed");
        auto caption=phase+(chinese?"  出口前 "+lead+" 米达到 "+speed+" kt":
            "  "+speed+" kt at "+lead+" m before exit");
        if(btv_form.auto_taxi_armed&&!btv_form.exit_track.empty())caption+=chinese?"  → 自动滑行":"  → Auto taxi";
        label(20,64,caption.c_str(),green);
    }
}
void btv_key(XPLMWindowID w,char key,XPLMKeyFlags flags,char virtual_key,void*,int losing) {
    if(losing) {btv_form.focused=btv_form.replace=false;return;}
    if(!enabled||!btv_form.focused||!XPLMGetWindowIsVisible(w)||!(flags&xplm_DownFlag))return;
    if(key==27) {close_btv_window();return;}
    if(key==9) {
        const auto count=btv_fields.size();
        focus_btv_field((btv_form.selected+((flags&xplm_ShiftFlag)?count-1:1))%count);
        return;
    }
    if(flags&xplm_ControlFlag) {
        if(virtual_key==XPLM_VK_A)btv_form.replace=true;
        return;
    }
    auto& field=btv_form.fields[btv_form.selected];
    const auto previous=field;
    const unsigned char c=static_cast<unsigned char>(key);
    if(key==8||virtual_key==XPLM_VK_DELETE) {
        if(btv_form.replace)field.clear();
        else if(!field.empty())field.pop_back();
    } else if((c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||
              (c=='-'&&btv_form.selected==2)) {
        constexpr size_t limits[]={4,3,16};
        if(btv_form.replace)field.clear();
        if(field.size()<limits[btv_form.selected])field+=static_cast<char>(std::toupper(c));
    } else return;
    btv_form.replace=false;
    if(field!=previous)disengage_btv();
}
int btv_click(XPLMWindowID w,int x,int y,XPLMMouseStatus action,void*) {
    if(!enabled)return 1;
    if(action!=xplm_MouseDown) {
        if(action==xplm_MouseUp&&btv_form.focused)popup_edit_buttons=popup_mouse_buttons();
        return 1;
    }
    int l,t,r,b;XPLMGetWindowGeometry(w,&l,&t,&r,&b);
    const Vec2 p{double(x-l),double(y-b)};
    for(size_t i=0;i<btv_fields.size();++i)if(btv_fields[i].contains(p)) {
        popup_edit_buttons=popup_mouse_buttons();
        focus_btv_field(i);
        return 1;
    }
    blur_route_field();
    blur_btv_field();
    if(btv_arm_button.contains(p))toggle_btv_arm();
    else if(btv_taxi_arm_button.contains(p))toggle_btv_taxi_arm();
    else if(btv_close_button.contains(p))close_btv_window();
    return 1;
}
GLuint about_texture=0;
GLContext about_context=nullptr;
void about_release() {
    if(about_texture&&current_gl_context()==about_context)glDeleteTextures(1,&about_texture);
    about_texture=0;about_context=nullptr;
}
void about_draw(XPLMWindowID w,void*) {
    DrawingState drawing_state(graphics,restore_graphics);
    int l,t,r,b;XPLMGetWindowGeometry(w,&l,&t,&r,&b);
    if(!about_texture||about_context!=current_gl_context()) {
        about_texture=0;
        try {
            const auto pixels=raster_about_panel(version);
            GLint unpack=0;glGetIntegerv(0x88EF,&unpack);
            using BindBuffer=void(APIENTRY*)(GLenum,GLuint);
            auto bind_buffer=gl_proc<BindBuffer>("glBindBuffer");
            if(unpack&&!bind_buffer)return;
            if(unpack)bind_buffer(0x88EC,0);
            glPushClientAttrib(GL_CLIENT_PIXEL_STORE_BIT);
            glPixelStorei(GL_UNPACK_ALIGNMENT,1);glPixelStorei(GL_UNPACK_ROW_LENGTH,0);
            glPixelStorei(GL_UNPACK_SKIP_ROWS,0);glPixelStorei(GL_UNPACK_SKIP_PIXELS,0);
            int texture=0;XPLMGenerateTextureNumbers(&texture,1);about_texture=texture;
            XPLMBindTexture2d(texture,0);
            glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA8,about_width*2,about_height*2,0,0x80E1,GL_UNSIGNED_BYTE,pixels.data());
            glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_S,0x812F);
            glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_T,0x812F);
            glPopClientAttrib();if(unpack)bind_buffer(0x88EC,unpack);
            about_context=current_gl_context();
        } catch(const std::exception& e) {log(e.what());return;}
    }
    XPLMSetGraphicsState(0,1,0,0,1,0,0);XPLMBindTexture2d(about_texture,0);
    glTexEnvi(GL_TEXTURE_ENV,GL_TEXTURE_ENV_MODE,GL_MODULATE);glColor4f(1,1,1,1);
    glBegin(GL_QUADS);
    glTexCoord2f(0,0);glVertex2i(l,t);glTexCoord2f(1,0);glVertex2i(r,t);
    glTexCoord2f(1,1);glVertex2i(r,b);glTexCoord2f(0,1);glVertex2i(l,b);
    glEnd();
}
int about_click(XPLMWindowID,int,int,XPLMMouseStatus,void*) {return 1;}
void about_key(XPLMWindowID w,char key,XPLMKeyFlags flags,char,void*,int losing) {
    if(!losing&&(flags&xplm_DownFlag)&&key==27) {
        XPLMSetWindowIsVisible(w,0);XPLMTakeKeyboardFocus(nullptr);
    }
}
void toggle_window() {if(window) {if(input_owner==2)release_input();
    const bool visible=!XPLMGetWindowIsVisible(window);
    if(visible)confirm_first_oans_position();
    XPLMSetWindowIsVisible(window,visible);}}
void menu_action(void*,void* item) {
    OANS_TRACE_SCOPE();
    const auto action=reinterpret_cast<std::intptr_t>(item);
    OANS_TRACE("Menu action="+std::to_string(action));
    if(!enabled&&action!=1&&action!=5&&action!=23)return;
    switch(action) {
        case 1:toggle_window();break;
        case 2:release_input();toggle_nd(0);break;
        case 3:release_input();toggle_nd(1);break;
        case 4:release_input();config.test=!config.test;log(config.test?"ND test pattern ON":"ND test pattern OFF");break;
        case 5:diagnostics();break;
        case 6:release_input();status="CONFIG RELOADED";fms_port.clear(true);fms_bind_at=0;fms_generation_seen=0;read_config();bind_refs();inspect_model();diagnostics();break;
        case 8:nearest_airport();break;
        case 9:open_panel(0,Panel::map_data);break;
        case 10:open_panel(1,Panel::map_data);break;
        case 11:open_panel(0,Panel::airport);break;
        case 12:open_panel(1,Panel::airport);break;
        case 13:if(zoom_uses_buttons())zoom(views[0],true);break;
        case 14:if(zoom_uses_buttons())zoom(views[0],false);break;
        case 15:if(zoom_uses_buttons())zoom(views[1],true);break;
        case 16:if(zoom_uses_buttons())zoom(views[1],false);break;
        case 17:views[0].follow=true;break;
        case 18:views[1].follow=true;break;
        case 19:toggle_test_window();break;
        case 30:open_route_plan();break;
        case 43:open_btv_window();break;
        case 23:if(about_window) {XPLMSetWindowIsVisible(about_window,1);XPLMTakeKeyboardFocus(about_window);}break;
        case 20:case 21:case 22:case 24:case 25:case 26:case 27:case 28:case 29:case 31:case 32:case 33:case 34:case 35:case 36:case 37:case 38:case 39:case 40:case 41:case 42:case 44:case 45:case 46:case 47: {
            const auto zoom_choice=std::find(std::begin(zoom_mode_actions),std::end(zoom_mode_actions),action);
            const bool change_zoom_mode=zoom_choice!=std::end(zoom_mode_actions);
            const bool change_zoom=action==42||action==44||change_zoom_mode;
            if(change_zoom_mode&&(native_range_knob()||config.zoom_buttons))break;
            release_input();
            const bool language=action==40||action==41;
            const bool detail=action>=34&&action<=39;
            const bool bar=action==22;
            const bool cursor=action>=24&&action<=27;
            const bool mcdu2=action==28||action==31||action==33;
            const bool adsb=action==29;
            const bool takeoff=action==32;
            if(language) {
                config.language=action==40?MenuLanguage::english:MenuLanguage::chinese;
                update_language_menu();
            } else if(change_zoom) {
                if(native_range_knob())config.native_zoom_wheel=action==44;
                else if(change_zoom_mode)config.zoom_mode=static_cast<ZoomMode>(zoom_choice-std::begin(zoom_mode_actions));
                else config.zoom_buttons=action==42;
                update_zoom_menu();
            } else if(detail) {
                config.detail_quality=static_cast<int>(action-34);
                for(int i=0;i<6;++i)check_menu_action(34+i,config.detail_quality==i);
                log(std::string("Detail Quality ")+detail_quality_settings[config.detail_quality]);
            } else if(takeoff) {
                config.close_when_takeoff=!config.close_when_takeoff;
                check_menu_action(32,config.close_when_takeoff);
                log(config.close_when_takeoff?"Close oans when TO ON":"Close oans when TO OFF");
            } else if(adsb) {
                config.adsb_in=!config.adsb_in;traffic_sample_at=0;
                if(!config.adsb_in)traffic_targets.clear();
                check_menu_action(29,config.adsb_in);
                log(config.adsb_in?"ADS-B IN ON":"ADS-B IN OFF");
            } else if(mcdu2) {
                config.fms=action!=31;config.with_light=action==33;
                if(fms_port.uses_mcdu_sampling_setting()) {
                    fms_port.clear(true);fms_bind_at=0;fms_generation_seen=0;choose_at=0;
                }
                fms_port.set_light_mode(config.with_light);
                check_menu_action(28,config.fms&&!config.with_light);
                check_menu_action(33,config.with_light);
                check_menu_action(31,!config.fms);
                log(config.with_light?"MCDU2 sampling [a bit] light trigger":config.fms?"MCDU2 sampling [annoy] mcdu trigger":"MCDU2 sampling [silent] basic");
            } else if(cursor) {config.cursor_style=static_cast<int>(action-24);update_cursor_menu();}
            else if(bar) {
                config.status_bar=!config.status_bar;
                check_menu_action(22,config.status_bar);
            } else {config.simple_stand_names=action==20;update_stand_names();}
            current_surface.clear();
            surface_sample_at=0;
            surface_tracker.reset();
            const std::string setting=language?"language":change_zoom?(native_range_knob()?"native_zoom_wheel":"zoom_mode"):detail?"detail_quality":takeoff?"close_when_takeoff":adsb?"adsb_in":mcdu2?"fms_mcdu2_sampling":cursor?"cursor":bar?"stus_bar":"stand_name";
            std::ostringstream out;
            if(change_zoom&&native_range_knob()) {
                out<<setting<<'='<<(config.native_zoom_wheel?1:0)<<'\n';
            } else if(change_zoom) {
                out<<"zoom_input="<<(config.zoom_buttons?"buttons":"wheel")<<'\n';
                out<<"zoom_mode="<<zoom_settings[static_cast<int>(config.zoom_mode)]<<'\n';
            } else {
                out<<setting<<'='<<(language?(config.language==MenuLanguage::chinese?"chinese":"english"):detail?detail_quality_settings[config.detail_quality]:takeoff?(config.close_when_takeoff?"1":"0"):adsb?(config.adsb_in?"1":"0"):mcdu2?(config.with_light?"2":config.fms?"1":"0"):cursor?cursor_settings[config.cursor_style]:bar?(config.status_bar?"1":"0"):(config.simple_stand_names?"simple":"complex"))<<"\n";
            }
            if(!save_config_setting(setting,out.str()))log("Could not save "+setting+" setting");
            break;
        }
    }
}
int command(XPLMCommandRef,XPLMCommandPhase phase,void* data) {
    OANS_TRACE_SCOPE();if(phase==xplm_CommandBegin)menu_action(nullptr,data);return 1;}
void destroy_settings_menu() {
    for(auto i=submenus.rbegin();i!=submenus.rend();++i)if(*i)XPLMDestroyMenu(*i);
    submenus.clear();menu_bindings={};menu_label_bindings.clear();
    if(menu)XPLMDestroyMenu(menu);
    menu=nullptr;
}
void build_settings_menu();
void create_ui() {
    OANS_TRACE_SCOPE();
    int left,top,right,bottom;XPLMGetScreenBoundsGlobal(&left,&top,&right,&bottom);
    XPLMCreateWindow_t w{};w.structSize=sizeof w;w.left=left+80;w.top=std::min(top-40,bottom+860);
    w.right=w.left+660;w.bottom=std::max(bottom+20,w.top-780);w.visible=0;
    w.drawWindowFunc=popup_draw;w.handleMouseClickFunc=popup_click;w.handleKeyFunc=ui_key;
    w.handleCursorFunc=map_cursor;w.handleMouseWheelFunc=popup_wheel;w.handleRightClickFunc=popup_right;
    w.decorateAsFloatingWindow=xplm_WindowDecorationRoundRectangle;w.layer=xplm_WindowLayerFloatingWindows;
    window=XPLMCreateWindowEx(&w);if(window) {XPLMSetWindowTitle(window,"ToLiss OANS");XPLMSetWindowResizingLimits(window,620,700,1100,1200);}
    w.visible=1;w.decorateAsFloatingWindow=xplm_WindowDecorationNone;w.layer=xplm_WindowLayerFloatingWindows;
    w.drawWindowFunc=overlay_draw;w.handleMouseClickFunc=overlay_click;w.handleRightClickFunc=overlay_right;w.handleKeyFunc=ui_key;w.handleMouseWheelFunc=overlay_wheel;
    mouse_window=XPLMCreateWindowEx(&w);
    w.left=left+180;w.top=std::min(top-80,bottom+700);w.right=w.left+560;w.bottom=w.top-580;w.visible=0;
    w.decorateAsFloatingWindow=xplm_WindowDecorationRoundRectangle;
    w.drawWindowFunc=test_draw;w.handleMouseClickFunc=test_click;w.handleRightClickFunc=test_click;w.handleKeyFunc=test_key;w.handleMouseWheelFunc=test_wheel;
    w.handleCursorFunc=cursor_noop;
    test_window=XPLMCreateWindowEx(&w);
    if(test_window) {XPLMSetWindowTitle(test_window,"ToLiss OANS - Test");XPLMSetWindowResizingLimits(test_window,560,580,560,580);}
    w.left=left+std::max(0,(right-left-about_width)/2);w.top=top-std::max(30,(top-bottom-about_height)/2);
    w.right=w.left+about_width;w.bottom=w.top-about_height;
    w.drawWindowFunc=about_draw;w.handleMouseClickFunc=about_click;w.handleRightClickFunc=about_click;w.handleKeyFunc=about_key;
    about_window=XPLMCreateWindowEx(&w);
    if(about_window) {XPLMSetWindowTitle(about_window,"ToLiss OANS - About");XPLMSetWindowResizingLimits(about_window,about_width,about_height,about_width,about_height);}
    w.left=left+120;w.top=top-100;w.right=w.left+640;w.bottom=w.top-200;
    w.drawWindowFunc=route_draw;w.handleMouseClickFunc=route_click;w.handleRightClickFunc=popup_right_click;
    w.handleKeyFunc=route_key_input;w.handleMouseWheelFunc=nullptr;
    route_window=XPLMCreateWindowEx(&w);
    if(route_window){update_route_title();XPLMSetWindowResizingLimits(route_window,640,200,640,200);}
    w.right=w.left+440;w.bottom=w.top-232;
    w.drawWindowFunc=btv_draw;w.handleMouseClickFunc=btv_click;w.handleRightClickFunc=popup_right_click;w.handleKeyFunc=btv_key;
    btv_window=XPLMCreateWindowEx(&w);
    if(btv_window){XPLMSetWindowTitle(btv_window,"ToLiss OANS - BTV");XPLMSetWindowResizingLimits(btv_window,440,232,440,232);}
    menu_item=XPLMAppendMenuItem(XPLMFindPluginsMenu(),"ToLiss OANS",nullptr,0);
    const char* labels[]={"Popup OANS","Toggle captain ND map","Toggle FO ND map","Toggle ND calibration pattern","Write interface / click report","Reload config and aircraft profile","","Return to nearest airport",
        "Captain ND MAP DATA","FO ND MAP DATA","Captain ND ARPT SEL","FO ND ARPT SEL","Captain OANS zoom in","Captain OANS zoom out","FO OANS zoom in","FO OANS zoom out","Captain center on aircraft","FO center on aircraft"};
    const char* paths[]={"toliss_oans/window","toliss_oans/capt_nd","toliss_oans/fo_nd","toliss_oans/test_pattern","toliss_oans/diagnostics","toliss_oans/reload","","toliss_oans/nearest",
        "toliss_oans/capt_panel","toliss_oans/fo_panel","toliss_oans/capt_airport","toliss_oans/fo_airport","toliss_oans/capt_range_in","toliss_oans/capt_range_out","toliss_oans/fo_range_in","toliss_oans/fo_range_out","toliss_oans/capt_center","toliss_oans/fo_center"};
    for(int i=0;i<18;++i) {
        if(i==6)continue; // Retired command slot; preserve existing OANS action IDs.
        auto token=reinterpret_cast<void*>(static_cast<std::intptr_t>(i+1));
        auto c=XPLMCreateCommand(paths[i],labels[i]);
        XPLMRegisterCommandHandler(c,command,1,token);commands.push_back({c,i+1});
    }
    auto route_token=reinterpret_cast<void*>(static_cast<std::intptr_t>(30));
    auto route_command=XPLMCreateCommand("toliss_oans/route_plan","Open taxi route planner");
    XPLMRegisterCommandHandler(route_command,command,1,route_token);commands.push_back({route_command,30});
    auto test_token=reinterpret_cast<void*>(static_cast<std::intptr_t>(19));
    auto test_command=XPLMCreateCommand("toliss_oans/test","Open runway advisory test window");
    XPLMRegisterCommandHandler(test_command,command,1,test_token);commands.push_back({test_command,19});
    for(const char* name:{"sim/flight_controls/left_brake","sim/flight_controls/right_brake",
        "sim/flight_controls/brakes_regular","sim/flight_controls/brakes_max",
        "sim/flight_controls/brakes_toggle_regular","sim/flight_controls/brakes_toggle_max",
        "sim/flight_controls/park_brake_set","sim/flight_controls/park_brake_toggle",
        "sim/flight_controls/park_brake_valve_close","sim/flight_controls/park_brake_valve_toggle"}) {
        if(const auto ref=XPLMFindCommand(name)) {
            void* token=std::strstr(name,"park_brake")?static_cast<void*>(&taxi_refs):nullptr;
            XPLMRegisterCommandHandler(ref,taxi_brake_command,1,token);
            taxi_brake_commands.push_back({ref,token});
        }
    }
    for(const char* name:{"toliss_airbus/park_brake_set","toliss_airbus/park_brake_toggle","toliss_airbus/park_brake_hold"}) {
        if(const auto ref=XPLMFindCommand(name)) {
            XPLMRegisterCommandHandler(ref,taxi_brake_command,1,&taxi_refs);
            taxi_brake_commands.push_back({ref,&taxi_refs});
        }
    }
    build_settings_menu();
}
void build_settings_menu() {
    native_zoom_menu=native_range_knob();
    menu=XPLMCreateMenu("ToLiss OANS",XPLMFindPluginsMenu(),menu_item,menu_action,nullptr);
    std::map<std::string,XPLMMenuID> parents{{"root",menu}};
    for(const auto& entry:menu_layout) {
        if(native_zoom_menu&&std::strcmp(entry.parent,"zoom_mode")==0&&entry.action!=42&&entry.action!=44) {
            menu_label_bindings.push_back({}); // Preserve layout indices for language changes.
            continue;
        }
        const auto parent=parents.at(entry.parent);
        if(entry.action<0) {
            XPLMAppendMenuSeparator(parent);
            menu_label_bindings.push_back({});
            continue;
        }
        const auto token=reinterpret_cast<void*>(static_cast<std::intptr_t>(entry.action));
        const auto label=settings_label(entry.id,entry.label,chinese_menu());
        const int index=XPLMAppendMenuItem(parent,label,token,0);
        menu_label_bindings.push_back({parent,index});
        if(entry.action==0) {
            const auto child=XPLMCreateMenu(label,parent,index,menu_action,nullptr);
            parents.emplace(entry.id,child);submenus.push_back(child);
        } else menu_bindings.at(entry.action)={parent,index};
    }
    const auto& btv_menu=menu_bindings.at(43);
    if(btv_menu.menu&&btv_menu.index>=0)
        XPLMEnableMenuItem(btv_menu.menu,btv_menu.index,0);
    update_stand_names();
    update_cursor_menu();
    update_language_menu();
    for(int i=0;i<6;++i)check_menu_action(34+i,config.detail_quality==i);
    check_menu_action(22,config.status_bar);
    update_zoom_menu();
    check_menu_action(28,config.fms&&!config.with_light);
    check_menu_action(33,config.with_light);
    check_menu_action(31,!config.fms);
    check_menu_action(29,config.adsb_in);
    check_menu_action(32,config.close_when_takeoff);
}
float tick(float elapsed,float,int,void*) {
    OANS_TRACE_SCOPE();
    try {
        heartbeat=XPLMGetElapsedTime();
        if(!enabled) {traffic_targets.clear();return .1f;}
        update_popup_edit_focus();
        if(btv_form.loading)collect_btv_airport();
        if(heartbeat>=bind_at) {bind_at=heartbeat+5;bind_refs();}
        if(heartbeat>=traffic_sample_at) {traffic_sample_at=heartbeat+.1;refresh_tcas_targets();}
        const bool fms_without_display=aircraft_probe_complete&&aircraft_backend&&aircraft_backend->fms_without_display;
        if(!aircraft_ok&&heartbeat>=model_check_at) {
            model_check_at=fms_without_display?std::numeric_limits<double>::infinity():heartbeat+5;
            inspect_model();
        }
        // Rebuild outside menu callbacks when the aircraft changes.
        if(menu&&native_zoom_menu!=native_range_knob()) {
            destroy_settings_menu();
            build_settings_menu();
        }
        collect_airport_index();
        if(aircraft_ok&&ff767_nd()&&!ff767_draw_registered) {
            // FF's avionics writes the lit panel in the gauges phase too.
            // Register after its datarefs appear, as in the verified live probe.
            if(draw_registered)XPLMUnregisterDrawCallback(gauge_draw,xplm_Phase_Gauges,0,nullptr);
            ff767_draw_registered=draw_registered=XPLMRegisterDrawCallback(gauge_draw,xplm_Phase_Gauges,0,nullptr)!=0;
            display_log("FF767 lit-panel callback registered="+std::to_string(draw_registered));
        }
        if(aircraft_report_pending)diagnostics();
        log_display_state();
        fms_port.set_light_mode(config.with_light);
        if((aircraft_ok||fms_without_display)&&heartbeat>=fms_bind_at) {
            fms_bind_at=heartbeat+5;
            if(fms_port.sampling_enabled(config.fms))fms_port.bind();else fms_port.bind_activity();
        }
        const bool fms_usable=fms_without_display||(aircraft_ok&&aircraft_backend->powered(aircraft_data));
        // Process deferred crew-edited INIT reads even with automation off.
        fms_port.tick_direct(heartbeat,fms_usable);
        if(fms_port.sampling_enabled(config.fms))fms_port.tick(heartbeat,fms_usable);
        if(fms_generation_seen!=fms_port.generation()) {
            fms_generation_seen=fms_port.generation();
            choose_at=0;
        }
        const bool position_ready=aircraft_position_ready();
        // Airports are shared by the existing three views. PLAN's default is
        // active when either physical selector is PLAN or the PLAN popup is open.
        const bool plan_context=plan_airport_supported()&&(nd_mode(0)==4||nd_mode(1)==4||
            (window&&XPLMGetWindowIsVisible(window)));
        if(plan_context!=last_plan_context) {last_plan_context=plan_context;choose_at=0;}
        if(plan_context)airborne_open_locked=false;
        const bool airborne=dr("ground").numeric(2)&&value("ground",0)==0&&
            value("ground",1)==0&&value("ground",2)==0;
        if(three_stage_nd()&&aircraft_ok&&dr("ground").numeric(0)&&dr("ground").numeric(1)&&dr("ground").numeric(2)) {
            if(airborne)mk_was_airborne=true;
            else if(mk_was_airborne) {
                mk_was_airborne=false;
                nearest_airport();
                log("MAGKNIGHT touchdown: select nearest airport");
            }
        } else mk_was_airborne=false;
        const bool enroute=airborne&&aircraft_backend&&dr("plan_phase").numeric()&&
            plan_enroute_phase(aircraft_backend->id,value("plan_phase",0,-1));
        if(!position_ready&&!manual_airport&&!airport_position_pending)nearest_airport();
        if(position_ready&&index_ready&&airport_position_pending&&!manual_airport) {
            std::optional<IndexEntry> nearby;
            if(airborne_open_pending&&!plan_context)nearby=plan_airport_selection.select_airborne_open(
                active_airport_index(),fms_port.plan(),value("lat"),value("lon"));
            else if(plan_context)nearby=plan_airport_selection.select(active_airport_index().entries(),fms_port.plan(),
                value("lat"),value("lon"),enroute);
            if(!nearby&&(!airborne_open_pending||plan_context))nearby=active_airport_index().nearest(value("lat"),value("lon"));
            airborne_open_locked=airborne_open_pending&&!plan_context;
            airborne_open_pending=false;
            airport_position_pending=false;choose_at=heartbeat+airport_query_interval;
            if(nearby) {request_airport(*nearby);status="LOADING "+nearby->icao;}
            else {airport_map_loading=false;status="ARPT NAV NOT AVAIL";}
            log("OANS position confirmed: "+(nearby?nearby->icao:"NO NEARBY AIRPORT"));
        }
        if((input_owner>=0&&input_owner<2&&!nd_available(input_owner))||
           (input_owner==2&&!XPLMGetWindowIsVisible(window)))release_input();
        if(captured_view>=0&&captured_view<2&&!nd_overlay_available(captured_view))release_input();
        if(advisory_test.focused&&test_window&&!XPLMGetWindowIsVisible(test_window)) {
            XPLMTakeKeyboardFocus(nullptr);advisory_test.focused=false;
        }
        if(index_ready)for(int id=0;id<3;++id)if(views[id].panel==Panel::airport&&!search_built[id])refresh_search(id);
        const bool query_advisory_airport=index_ready&&heartbeat>=advisory_choose_at;
        const auto nearest_advisory_airport=query_advisory_airport?
            active_airport_index().nearest(value("lat"),value("lon")):std::nullopt;
        {
            std::lock_guard<std::mutex> lock(db_mutex);
            if(pending_advisory) {
                if(pending_advisory->icao==advisory_requested)advisory_airport=std::move(pending_advisory);
                pending_advisory.reset();
            }
            if(query_advisory_airport) {
#ifdef FALCON_G3000
                advisory_choose_at=heartbeat+2;
#else
                advisory_choose_at=heartbeat+airport_query_interval;
#endif
                const auto& nearby=nearest_advisory_airport;
                if(!nearby) {advisory_airport.reset();advisory_requested.clear();advisory_request.reset();}
                else if(nearby->icao!=advisory_requested||(!advisory_airport&&!advisory_request)) {
#ifdef FALCON_G3000
                    facade_result.reset();facade_job=*nearby;building_cv.notify_one();
#endif
                    advisory_requested=nearby->icao;advisory_request=*nearby;advisory_airport.reset();db_cv.notify_one();
                }
            }
        }
#ifdef FALCON_G3000
        if(taxi3d::device)taxi3d::update();
#endif
        RunwayAheadInput advisory_input;
        if(advisory_airport)advisory_input.position=local(value("lat"),value("lon"),advisory_airport->lat,advisory_airport->lon);
        advisory_input.speed=value("speed");advisory_input.heading=value("psi");
        advisory_input.ground=value("ground",1)>0||value("ground",2)>0;advisory_input.paused=value("paused")!=0;
        advisory_input.valid=aircraft_ok&&profile_ok&&dr("lat").numeric()&&dr("lon").numeric()&&dr("speed").numeric()&&
            dr("psi").numeric()&&dr("ground").numeric(2)&&std::isfinite(value("lat"))&&std::isfinite(value("lon"));
        runway_advisory.update(advisory_airport.get(),advisory_input,elapsed);
        // Consume ready ownship runway geometry before handling touchdown.
        update_ecam_oans();
        update_magknight_range();
        if(landing_airport_pending&&index_ready) {
            std::optional<IndexEntry> target;
            const auto& plan=fms_port.plan();
            if(plan.observed)target=find_airport(active_airport_index().entries(),plan.destination.airport);
            if(!target&&position_ready)
                target=active_airport_index().nearest(value("lat"),value("lon"),std::numeric_limits<double>::infinity());
            if(target) {
                landing_airport_pending=false;landing_airport_locked=true;
                manual_airport=false;airport_position_pending=false;
                if(target->icao!=last_requested||(!airport&&!airport_map_loading))request_airport(*target);
                log("ECAM 7->8: auto OANS airport="+target->icao);
            } else if(position_ready) {
                landing_airport_pending=false;status="ARPT NAV NOT AVAIL";
                log("ECAM 7->8: auto OANS airport unavailable");
            }
        }
        std::shared_ptr<Airport> loaded;std::shared_ptr<A350Map> loaded_map;std::string err,map_note,map_icao;
        {std::lock_guard<std::mutex> lock(db_mutex);loaded=std::move(pending_airport);loaded_map=std::move(pending_map);
            map_note=std::move(pending_map_note);pending_map_note.clear();
            map_icao=std::move(pending_map_icao);pending_map_icao.clear();
            pending_map_is_building_refresh=false;
            err=std::move(worker_error);worker_error.clear();}
        if(!err.empty()) {status="AIRPORT DATA ERROR: "+err;log(status);}
        if(!route_pending_icao.empty()&&(!err.empty()||last_requested!=route_pending_icao)) {
            route_message=err.empty()?RouteMessage{"Airport selection changed. Apply the route again.","所选机场已更改，请重新应用路线。"}:
                RouteMessage{"Airport load failed: "+err,"机场数据加载失败，请查看日志。"};
            route_pending_icao.clear();route_pending_query.clear();
        }
        if(advisory_test.pending&&(!err.empty()||last_requested!=advisory_test.requested_airport)) {
            stop_advisory_test();advisory_test.message=err.empty()?"Airport selection changed. Enable test again.":"AIRPORT LOAD FAILED: "+err;
        }
        if(loaded&&loaded->icao!=last_requested) {log("Discarded superseded airport load: "+loaded->icao);loaded.reset();}
        if(loaded) {
            airport_map_loading=false;
            clear_route_plan(false);route_message={"Airport changed. Apply a route for the current airport.","机场已更改，请为当前机场应用路线。"};
            status="AIRPORT LOADED";airport=std::move(loaded);a350_map=std::move(loaded_map);runway_index=-1;
            if(manual_airport&&!advisory_test.active&&!advisory_test.pending)
                plan_airport_selection.consult(airport->icao);
            if(!map_note.empty())log(map_note);
            for(auto& s:views) {
                s.follow=!manual_airport;
                s.center=local(airport->reference.lat,airport->reference.lon,airport->lat,airport->lon);
                s.feature_selection=-1;s.crosses.clear();s.flags.clear();
            }
            for(auto& items:map_features)items.clear();
            for(const auto& r:airport->runways)map_features[0].push_back({r.name,r.start+r.axis()*r.displaced});
            std::map<std::string,std::pair<Vec2,int>> taxi_points;
            for(const auto& e:airport->edges)if(!e.runway&&!e.name.empty()) {
                auto a=airport->nodes.find(e.a),b=airport->nodes.find(e.b);
                if(a!=airport->nodes.end()&&b!=airport->nodes.end()) {auto& item=taxi_points[e.name];item.first=item.first+(a->second+b->second)*.5;++item.second;}
            }
            for(const auto& item:taxi_points)map_features[1].push_back({item.first,item.second.first*(1.0/item.second.second)});
            update_stand_names();
            if(a350_map)if(const auto tower=a350_map->tower())
                map_features[3].push_back({"TWR",local(tower->lat,tower->lon,airport->lat,airport->lon)});
            std::sort(map_features[2].begin(),map_features[2].end(),[](const auto& a,const auto& b){return a.name<b.name;});
            for(auto& view:views) {view.feature_selection=-1;view.feature_dropdown=view.feature_initial_dropdown=false;view.feature_first=0;view.feature_initial='-';}
            status="LOADED "+airport->icao+" "+airport->name;log(status);select_runway(0);
            finish_advisory_test();
            if(route_pending_icao==airport->icao) {
                const auto query=route_pending_query;route_pending_icao.clear();route_pending_query.clear();
                activate_route_plan(query);
            }
        } else if(loaded_map&&airport&&map_icao==airport->icao&&map_icao==last_requested) {
            a350_map=std::move(loaded_map);
            if(!map_note.empty())log(map_note);
        } else if(!map_note.empty()&&airport&&map_icao==airport->icao&&map_icao==last_requested) {
            log(map_note);
        }
        if(!three_stage_nd()&&index_ready&&position_ready&&!airport_position_pending&&heartbeat>choose_at&&!manual_airport&&!airborne_open_locked&&!landing_airport_locked&&!landing_airport_pending&&input_owner<0) {
            choose_at=heartbeat+airport_query_interval;
            std::optional<IndexEntry> target;
            {
                auto nearby=active_airport_index().nearest(value("lat"),value("lon"));
                const auto& p=fms_port.plan();
                if(plan_context) {
                    target=plan_airport_selection.select(active_airport_index().entries(),p,value("lat"),value("lon"),enroute);
                    if(!target)target=nearby;
                } else {
                    auto dest=p.observed?find_airport(active_airport_index().entries(),p.destination.airport):std::nullopt;
                    if(airborne&&dest) {
                        const bool near_dep=nearby&&nearby->icao!=dest->icao&&
                            length(local(value("lat"),value("lon"),nearby->lat,nearby->lon))<15000&&
                            (nearby->icao==p.origin.airport||(airport&&nearby->icao==airport->icao));
                        if(!near_dep||length(local(value("lat"),value("lon"),dest->lat,dest->lon))<40000)target=dest;
                    }
                    if(!target&&(!airport||length(local(value("lat"),value("lon"),airport->lat,airport->lon))>60000))target=nearby;
                }
            }
            if(target&&target->icao!=last_requested)request_airport(*target);
        }
        if(!config.status_bar||!airport||airport_map_loading||!aircraft_position_ready()||
           !dr("ground").numeric(2)||(value("ground",0)<=0&&value("ground",1)<=0&&value("ground",2)<=0)) {
            current_surface.clear();surface_sample_at=0;surface_tracker.reset();
        } else if(heartbeat>=surface_sample_at) {
            surface_sample_at=heartbeat+.5;
            current_surface=surface_tracker.update(*airport,local(value("lat"),value("lon"),airport->lat,airport->lon),value("psi"),heartbeat,config.simple_stand_names);
        }
        update_btv_taxi_handoff(elapsed);
        update_btv(elapsed);
        update_auto_taxi(elapsed);
        if(mouse_window) {int l,tp,r,b;XPLMGetScreenBoundsGlobal(&l,&tp,&r,&b);XPLMSetWindowGeometry(mouse_window,l,tp,r,b);}
    } catch(const std::exception& e) {
        if(taxi_active())release_auto_taxi();
        if(btv_form.target||btv_form.loading||btv_handoff)
            disengage_btv({"BTV off. Flight loop error.","BTV 已退出，控制循环发生错误。"});
        status="FLIGHT LOOP ERROR";log(e.what());
    }
    return -1;
}
void cleanup() {
    efis::uninstall();
#ifdef FALCON_G3000
    taxi3d::stop();
#endif
    landing_airport_pending=false;landing_airport_locked=false;oans_ecam_phase=0;
    mk_was_airborne=false;
    OANS_TRACE_SCOPE();
    enabled=false;release_auto_taxi();disengage_btv();fms_port.clear(true);release_input();finish_worker();
    traffic_targets.clear();
    a350_map.reset();pending_map.reset();a350_ui.reset();map_font.release();
    for(auto& texture:map_textures)texture.release();
    for(auto& texture:map_label_textures)texture.release();
    for(auto& owner:texture_maps)owner.reset();
    runway_advisory.reset();advisory_airport.reset();pending_advisory.reset();advisory_request.reset();advisory_requested.clear();advisory_choose_at=0;
    advisory_test=AdvisoryTest{};
    if(loop_registered)XPLMUnregisterFlightLoopCallback(tick,nullptr);
    loop_registered=false;
    if(draw_registered)XPLMUnregisterDrawCallback(gauge_draw,xplm_Phase_Gauges,0,nullptr);
    draw_registered=false;
    ff767_draw_registered=false;
    for(const auto& c:commands)XPLMUnregisterCommandHandler(c.first,command,1,reinterpret_cast<void*>(static_cast<std::intptr_t>(c.second)));
    commands.clear();
    for(const auto& [ref,token]:taxi_brake_commands)XPLMUnregisterCommandHandler(ref,taxi_brake_command,1,token);
    taxi_brake_commands.clear();
    if(mouse_window)XPLMDestroyWindow(mouse_window);
    mouse_window=nullptr;
    if(route_window)XPLMDestroyWindow(route_window);
    route_window=nullptr;route_window_title.clear();route_focused=speed_focused=false;clear_route_plan();
    if(btv_window)XPLMDestroyWindow(btv_window);
    btv_window=nullptr;btv_form={};
    btv_airport_request.reset();pending_btv_airport.reset();
    about_release();
    if(about_window)XPLMDestroyWindow(about_window);
    about_window=nullptr;
    if(test_window)XPLMDestroyWindow(test_window);
    test_window=nullptr;
    if(window)XPLMDestroyWindow(window);
    window=nullptr;
    destroy_settings_menu();
    current_surface.clear();
    if(menu_item>=0)XPLMRemoveMenuItem(XPLMFindPluginsMenu(),menu_item);
    menu_item=-1;
}
}
PLUGIN_API int XPluginStart(char* name,char* signature,char* description) {
    // Resolve our own DLL before calling any XPLM interface, so startup faults
    // in SDK/provider calls can still leave a breadcrumb in detail.log.
    try {
#ifdef _WIN32
        HMODULE module=nullptr;wchar_t binary[32768]={};
        if(GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            reinterpret_cast<LPCWSTR>(&XPluginStart),&module)&&GetModuleFileNameW(module,binary,32768)) {
            plugin_dir=std::filesystem::path(binary).parent_path().parent_path();
            if(!detail::initialize(plugin_dir,version))XPLMDebugString("[ToLissOANS] Cannot open detail.log in plugin directory\n");
        }
#else
        Dl_info module{};
        if(dladdr(reinterpret_cast<const void*>(&XPluginStart),&module)&&module.dli_fname) {
            plugin_dir=std::filesystem::u8path(module.dli_fname).parent_path().parent_path();
            if(!detail::initialize(plugin_dir,version))XPLMDebugString("[ToLissOANS] Cannot open detail.log in plugin directory\n");
        }
#endif
    }catch(...) {XPLMDebugString("[ToLissOANS] Cannot initialize detail.log\n");}
    OANS_TRACE_SCOPE();OANS_TRACE(std::string("XPluginStart build=")+detail::flavor);
    std::strcpy(name,detail::debug?"ToLiss OANS (debug)":"ToLiss OANS");std::strcpy(signature,"org.toliss-oans.experimental");
    std::strcpy(description,"Airport navigation display for supported X-Plane aircraft.");
    try {
        XPLMEnableFeature("XPLM_USE_NATIVE_PATHS",1);XPLMEnableFeature("XPLM_USE_NATIVE_WIDGET_WINDOWS",1);
        char plugin[2048]={},root[2048]={};XPLMGetPluginInfo(XPLMGetMyID(),nullptr,plugin,nullptr,nullptr);XPLMGetSystemPath(root);
        plugin_dir=std::filesystem::u8path(plugin).parent_path().parent_path();sim_dir=std::filesystem::u8path(root);
        // Keep only this plugin session; individual messages append below.
        {std::ofstream diagnostics_log(plugin_dir/"diagnostics.log",std::ios::trunc);}
        display_log("ND_INSTALL path="+plugin_dir.u8string()+" expected_directory=00_ToLissOANS");
        if(plugin_dir.filename()!=std::filesystem::path("00_ToLissOANS"))
            display_log("ND_INSTALL WARNING: unexpected plugin directory name; ND overlay may be overwritten due to plugin load order. Close X-Plane and rename this plugin directory to 00_ToLissOANS; keep only one OANS installation.");
        int xp_version=0,sdk_version=0;XPLMHostApplicationID host{};
#if OANS_DEBUG
        OANS_TRACE("SDK XPLMGetVersions begin");XPLMGetVersions(&xp_version,&sdk_version,&host);
        OANS_TRACE("Environment X-Plane="+std::to_string(xp_version)+" SDK="+std::to_string(sdk_version)+" host="+std::to_string(host)+" pointer_bits="+std::to_string(sizeof(void*)*8)+" plugin="+plugin_dir.u8string()+" sim="+sim_dir.u8string());
#else
        (void)xp_version;(void)sdk_version;(void)host;
#endif
        std::ifstream cycle_info(sim_dir/"Custom Data/cycle_info.txt");
        airport_database_status=read_airport_database_status(cycle_info);
        OANS_TRACE("Startup font load begin");
        if(!map_font.load(plugin_dir/"assets/font_b612_px2.bin"))log("B612 font missing or invalid; SDK font fallback");
        OANS_TRACE("Startup A350 UI initialization begin");
        a350_ui=std::make_unique<A350Map>(plugin_dir/"assets");
        const auto& bounds=a350_ui->oans_switch(false).bounds;
        oans_base_box={bounds[0],bounds[1],bounds[2],bounds[3]};
        set_oans_horizontal_offset(0);set_oans_vertical_offset(0);oans_slider_drag=false;
        nd_on[0]=nd_on[1]=false;
        aircraft_probe_complete=false;aircraft_report_pending=false;
        read_config();bind_refs(false);status="WAITING FOR AIRCRAFT IDENTIFICATION";create_ui();
        efis::install();
        start_worker();XPLMRegisterFlightLoopCallback(tick,-1,nullptr);loop_registered=true;
        OANS_TRACE("Register gauges draw callback begin");
        display_log("ND_REGISTER aircraft provider detection deferred to flight loop");
        draw_registered=XPLMRegisterDrawCallback(gauge_draw,xplm_Phase_Gauges,0,nullptr)!=0;
        display_log("ND_REGISTER callback_registered="+std::to_string(draw_registered)+" final_visibility=UNVERIFIED");
        OANS_TRACE("Register gauges draw callback result="+std::to_string(draw_registered));
        // Keep the initial registration: 00_ToLissOANS must load before the
        // aircraft systems for this callback to retain the final ND image.
        if(!draw_registered)status="ND DRAW CALLBACK UNAVAILABLE: USE PLUGIN WINDOW";
        fms_port.log_event=log;
        diagnostics();log("Native OANS plugin loaded. Aircraft identification pending first flight loop");return 1;
    } catch(const std::exception& e) {log(e.what());cleanup();detail::shutdown();return 0;}
}
PLUGIN_API void XPluginStop() {{OANS_TRACE_SCOPE();cleanup();OANS_TRACE("Plugin shutdown complete");}detail::shutdown();}
PLUGIN_API int XPluginEnable() {OANS_TRACE_SCOPE();enabled=true;
#ifdef FALCON_G3000
    taxi3d::start();
#endif
    return 1;}
PLUGIN_API void XPluginDisable() {
#ifdef FALCON_G3000
    taxi3d::stop();
#endif
    OANS_TRACE_SCOPE();enabled=false;release_auto_taxi();disengage_btv();traffic_targets.clear();runway_advisory.reset();stop_advisory_test();if(test_window)close_test_window();if(route_window)close_route_plan();close_btv_window();btv_form={};route_pending_icao.clear();route_pending_query.clear();fms_port.clear(true);release_input();status="PLUGIN DISABLED";}
PLUGIN_API void XPluginReceiveMessage(XPLMPluginID from,int message,void* param) {
    OANS_TRACE_SCOPE();OANS_TRACE("SDK message from="+std::to_string(from)+" message="+std::to_string(message)+" param="+std::to_string(reinterpret_cast<std::intptr_t>(param)));
    (void)from;
    if(message==XPLM_MSG_AIRPORT_LOADED||
       ((message==XPLM_MSG_PLANE_LOADED||message==XPLM_MSG_PLANE_UNLOADED)&&reinterpret_cast<std::intptr_t>(param)==0)) {
        release_auto_taxi();stop_advisory_test();if(test_window)close_test_window();
        clear_route_plan();if(route_window)close_route_plan();
        disengage_btv();close_btv_window();btv_form={};
        plan_airport_selection.reset();last_plan_context=false;
        nearest_airport();first_oans_open=true;
        runway_advisory.reset();advisory_airport.reset();advisory_choose_at=0;
        {std::lock_guard<std::mutex> lock(db_mutex);
            advisory_request.reset();pending_advisory.reset();advisory_requested.clear();}
        fms_port.clear(false);fms_bind_at=0;fms_generation_seen=0;
        if((message==XPLM_MSG_PLANE_LOADED||message==XPLM_MSG_PLANE_UNLOADED)&&reinterpret_cast<std::intptr_t>(param)==0)
            fms_port.reset_tracking();
    }
    if(message==XPLM_MSG_PLANE_UNLOADED&&reinterpret_cast<std::intptr_t>(param)==0) {
        oans_ecam_phase=0;
        ff767_draw_registered=false;
        mk_was_airborne=false;
        mk_range_control.reset();
        oans_arc[0]=oans_arc[1]=false;
        aircraft_probe_complete=profile_ok=aircraft_ok=false;
    }
    if(message==XPLM_MSG_PLANE_LOADED&&reinterpret_cast<std::intptr_t>(param)==0) {
        oans_ecam_phase=0;
        mk_was_airborne=false;
        oans_arc[0]=oans_arc[1]=false;
        status="AIRCRAFT RELOADED";bind_refs(false);aircraft_probe_complete=profile_ok=aircraft_ok=false;bind_at=0;model_check_at=0;
    }
}
