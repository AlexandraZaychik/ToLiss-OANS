#include "core.hpp"
#include "aircraft_limits.hpp"
#include "route_plan.hpp"
#include "auto_taxi.hpp"
#include "btv_taxi_handoff.hpp"
#include "taxi_capture.hpp"
#include "plan_airport.hpp"
#include "test_support.hpp"
#include <fstream>
#include <sstream>
#include <limits>
using namespace oans;
const char* fixture=
 "I\r\n1200 test\r\n1 0 0 0 XZ0001 Airport With Alias\r\n"
 "1302 icao_code ZTEST\r\n"
 "1302 iata_code tst\r\n"
 "1302 city Test City\r\n"
 "100 45 1 0 0.25 1 1 0 09 30.0 120.0 100 123 0 0 0 0 27 30.0 120.035 50 45 0 0 0 0\r\n"
 "110 1 0 0\r\n111 30.001 120.001\r\n112 30.001 120.005 30.002 120.004\r\n"
 "111 29.999 120.005\r\n113 29.999 120.001\r\n"
 "111 30.0002 120.002\r\n111 30.0002 120.003\r\n111 29.9998 120.003\r\n113 29.9998 120.002\r\n"
 "1300 30.002 120.004 90 gate jets Stand 42\r\n"
 "1301 C airline\r\n"
 "1300 30.002 120.005 90 gate jets A stand\r\n1301 A airline\r\n"
 "1300 30.002 120.005 90 gate jets B stand\r\n1301 B airline\r\n"
 "1300 30.002 120.005 90 gate jets D stand\r\n1301 D airline\r\n"
 "1300 30.002 120.005 90 gate jets E stand\r\n1301 E airline\r\n"
 "1300 30.002 120.005 90 gate jets F stand\r\n1301 F airline\r\n"
 "1300 30.002 120.010 90 gate jets Unknown\r\n"
 "1201 30.0 120.02 both 1\r\n1201 30.001 120.02 both 2\r\n"
 "1201 29.999 120.025 both 3\r\n1201 30.0 120.025 both 4\r\n"
 "1202 1 2 twoway taxiway_C A1\r\n1202 3 4 oneway taxiway_B ENTRY_ONLY\r\n"
 "1202 1 4 twoway runway 09/27\r\n99";

int main(){try{
    scenario("airport/parse-index-load");
    std::istringstream in(fixture);auto a=read_airport(in);
    verify(a.edges.size()==3&&a.edges[0].max_class=='C'&&a.edges[1].max_class=='B',"read taxiway size codes");
    verify(a.icao=="ZTEST"&&a.header_id=="XZ0001"&&a.iata=="TST"&&a.runways.size()==2,"ICAO authority and reciprocal runways");
    verify(a.runways[0].displaced==100&&a.runways[1].displaced==50&&a.runways[0].stopway_start==123&&a.runways[1].stopway_start==45,"directional threshold and stopway geometry");
    verify(a.pavements.size()==1&&a.pavements[0].rings.size()==2&&a.pavements[0].rings[0].size()>4&&a.stands.size()==4,"holes, curves and C-F stand filtering");
    const auto file=std::filesystem::temp_directory_path()/"oans-pruned-apt.dat";
    {std::ofstream out(file,std::ios::binary);out<<fixture;}
    auto index=scan_index(file);verify(index.size()==1&&load_airport(index[0]).icao==a.icao&&index[0].city=="Test City","index offset and metadata survive CRLF input");
    auto lower=index[0];lower.file="lower";lower.longest=9999;
    const AirportProximityIndex lookup({index[0]});
    verify(lookup.contains_icao("ztest")&&!lookup.contains_icao("")&&!lookup.contains_icao("XXXX"),"airport button ICAO membership");
    verify(canonical_index({index[0],lower}).size()==1&&find_airport({index[0],lower},"ZTEST")->file==file,"preferred scenery owns duplicate identity");
    std::filesystem::remove(file);

    scenario("airport/runway-pair-filter");
    IndexEntry e;e.icao="PAIR";e.longest=3000;e.runway_sizes={{3000,29},{1199,60}};
    verify(filter_airport_index({e},1200,30).empty(),"length and width must be satisfied by the SAME runway");
    e.runway_sizes.push_back({1200,30});verify(filter_airport_index({e},1200,30).size()==1,"exact dimensions qualify");

    scenario("airport/surface-tracker-crossing");
    Airport surface;surface.nodes={{1,{-100,0}},{2,{0,0}},{3,{100,0}},{4,{0,-100}},{5,{0,100}}};
    surface.edges={{1,2,false,false,"A"},{2,3,false,false,"A"},{4,2,false,false,"F"},{2,5,false,false,"F"}};
    SurfaceTracker tracker;
    verify(tracker.update(surface,{-10,0},90,0)=="A"&&tracker.update(surface,{0,0},0,.5)=="A"&&tracker.update(surface,{0,5},0,1)=="F","junction requires confirmed turn instead of nearest-edge flicker");
    verify(tracker.update(surface,{NAN,0},0,1.5).empty(),"invalid position clears stale surface");

    scenario("route/connected-departure-and-ribbon");
    Airport route;route.icao="ZTST";route.nodes={{1,{0,0}},{2,{100,0}},{3,{200,0}},{4,{300,0}}};
    route.edges={{1,2,false,false,"L1"},{2,3,false,false,"A"},{3,4,false,false,"A1"}};
    route.stands={{{-10,0},0,"Gate512Heavy"}};route.runways={{"02L","20R",{300,-500},{300,500},45}};
    auto r=make_route_plan(route,"[ZTST] 512 L1 A A1 RW02L");
    verify(bool(r)&&r.start_stand=="Gate512Heavy"&&r.points.front().x==-10&&r.points.back().x==300&&std::abs(r.metres-310)<1e-6,"tag, fuzzy stand and ordered connectivity");
    auto ribbon=route_ribbon(r.points);verify(!ribbon.empty()&&std::abs(ribbon[0][0].y-10)<1e-9,"route ribbon has 20 metre total width");

    scenario("route/airport-isolation");
    verify(!make_route_plan(route,"[ZUUU] 512 L1 A A1 RW02L"),"route cannot cross airport identity");
    scenario("route/disconnected-input");
    verify(!make_route_plan(route,"512 L1 A1 RW02L"),"named edges must connect in given order");
    scenario("route/projected-stand-oneway");
    auto paint_join=[](Airport& airport,Vec2 from,Vec2 vertex,Vec2 to) {
        const auto a=from-vertex,b=to-vertex;
        const auto enter=vertex+a*(40/length(a)),exit=vertex+b*(40/length(b));
        std::vector<Vec2> points;
        for(int i=0;i<=40;++i) {
            const auto t=i/40.0,v=1-t;
            points.push_back(enter*(v*v)+vertex*(2*v*t)+exit*(t*t));
        }
        airport.markings.push_back({60,std::move(points)});
    };
    Airport p;p.nodes={{1,{0,0}},{2,{100,0}},{3,{200,100}}};p.edges={{1,2,false,false,"C"},{2,3,false,true,"T1"}};p.stands={{{170,30},0,"25"}};
    paint_join(p,p.nodes.at(1),p.nodes.at(2),p.nodes.at(3));
    r=make_route_plan(p,"C T1 25");verify(bool(r)&&length(r.navigation_points[r.navigation_points.size()-2]-Vec2{150,50})<1e-9,"stand joins interior edge at perpendicular projection");
    verify(!make_route_plan(p,"25 T1 C")&&p.nodes.size()==3&&p.edges.size()==2,"reverse partial one-way is rejected without mutating geometry");

    scenario("route/stand-across-grass");
    Airport apron_route;
    apron_route.nodes={{1,{-100,0}},{2,{0,0}},{3,{100,0}},{4,{0,30}},{5,{100,30}}};
    apron_route.edges={{1,2,false,false,"A"},{2,3,false,false,"B"},{4,5,false,false,"C"}};
    apron_route.stands={{{70,17},180,"29"}};
    apron_route.pavements={{1,{{{-110,-10},{110,-10},{110,20},{-110,20}}}},
                           {1,{{{-10,24},{110,24},{110,35},{-10,35}}}}};
    const auto paved_draft=make_route_plan(apron_route,"A ... 29",std::nullopt,true);
    verify(paved_draft.expanded_input=="A B 29"&&make_route_plan(apron_route,paved_draft.expanded_input),
        "arrival planning uses the paved connection even when the taxiway across the grass is closer");
    verify(make_route_plan(apron_route,"C 29").error=="No paved connection between stand 29 and the route."&&
        make_route_plan(apron_route,"29 C").error=="No paved connection between stand 29 and the route.",
        "explicit routes cannot connect a stand across the grass in either direction");

    scenario("route/adjacent-painted-turns");
    const std::vector<Vec2> first_turn={{0,30},{20,8},{34,0},{42,0}};
    const std::vector<Vec2> offset_turn={{12,0},{20,-1},{34,-8},{54,-30}};
    const std::vector<Vec2> crossing_turn={{15,-18},{38,0},{54,15}};
    const std::vector<Vec2> connected_turn={{34,0},{45,0},{54,-1},{64,-9}};
    const std::vector<Vec2> separated_turn={{48,0},{54,-1},{64,-9}};
    verify(!adjacent_taxi_turns_join(first_turn,offset_turn,{0,0},{54,0}),
        "two turns cannot use overlapping but offset painted approaches");
    verify(!adjacent_taxi_turns_join(first_turn,crossing_turn,{0,0},{54,0}),
        "paint crossing the approach is not a tangent connection");
    verify(adjacent_taxi_turns_join(first_turn,connected_turn,{0,0},{54,0})&&
        adjacent_taxi_turns_join(first_turn,separated_turn,{0,0},{54,0}),
        "turns can share the same paint or have a straight leg between them");

    scenario("route/current-position-start");
    r=make_route_plan(route,"[ZTST] ppos-L1-A-A1-RW02L",Vec2{60,8});
    verify(bool(r)&&r.start_stand.empty()&&length(r.points.front()-Vec2{60,8})<1e-9&&
        length(r.points[1]-Vec2{60,0})<1e-9&&std::abs(r.metres-248)<1e-6,"PPOS starts at ownship and joins the first taxiway");
    r=make_route_plan(route,"PPOS-L1-A-A1-RW02L",Vec2{100,0});
    verify(bool(r)&&std::abs(r.metres-200)<1e-6,"PPOS at a junction proceeds to the next taxiway without backtracking");
    verify(!make_route_plan(p,"PPOS-T1-C",Vec2{150,50}),"PPOS still respects one-way partial taxiways");
    verify(make_route_plan(route,"PPOS-L1-A-A1-RW02L").error=="Current aircraft position is not available yet.","PPOS rejects unavailable position");
    verify(make_route_plan(route,"PPOS-L1-A-A1-RW02L",Vec2{60,151}).error=="Current position is too far from taxiway L1.","PPOS rejects a taxiway too far away");
    verify(make_route_plan(route,"L1-PPOS",Vec2{60,8}).error=="PPOS can only be the first route item.","PPOS is reserved for the start of a route");
    {
        auto sized=route;
        const auto required=aircraft_limits::taxiway_class("B738");
        sized.edges[0].max_class='C';
        sized.edges[1].max_class='B';
        sized.edges[2].max_class='E';
        verify(required=='C'&&!make_route_plan(sized,"512 L1 A A1 RW02L",{},false,false,{},{},required),
            "737 cannot use a B segment in a named route");
        const auto plan=[&]{return make_route_plan(sized,"PPOS ... RW02L",Vec2{60,8},true,false,{},{},required);};
        verify(!plan(),"gap planning cannot use a B segment");
        sized.edges.push_back({2,3,false,false,"D1",'D'});
        const auto alternate=plan();
        verify(alternate&&alternate.expanded_input.find("D1")!=std::string::npos,"737 takes the C D E route");
    }
    const auto departure=make_route_plan(route,"[ZTST] ppos ... rw02l",Vec2{60,8},true);
    verify(departure.expanded_input=="[ZTST] PPOS L1 A A1 RW02L"&&
        make_route_plan(route,departure.expanded_input,Vec2{60,8}),"planning fills the missing taxiways with an applicable route");
    const Vec2 at_gate{-8,2};
    const auto gate_plan=make_route_plan(route,"[ZTST] PPOS ... RW02L",at_gate,true,false,270,0);
    const auto gate_preview=make_route_plan(route,gate_plan.expanded_input,at_gate,false,false,270,0);
    verify(gate_plan.expanded_input==departure.expanded_input&&gate_preview&&
        gate_preview.start_stand=="Gate512Heavy"&&!gate_preview.position_join_metres&&
        length(gate_preview.points.front()-route.stands.front().pos)<1e-6,
        "parked PPOS uses the stand connector despite facing away and preserves PPOS for replay");
    verify(!make_route_plan(route,gate_plan.expanded_input,Vec2{5,0},false,true,270,1)&&
        !make_route_plan(route,gate_plan.expanded_input,Vec2{15,0},false,true,270,0),
        "moving near the stand or stopped beyond it restores the forward constraint");
    const auto pushed=make_route_plan(route,gate_plan.expanded_input,Vec2{15,0},false,true,90,0);
    verify(pushed&&pushed.start_stand.empty()&&pushed.position_join_metres&&
        length(pushed.points.front()-Vec2{15,0})<1e-6,"after pushback PPOS starts from the current position");
    // The nearer A7 is behind a northbound aircraft. Both exits lead
    // east to the same runway, whose preferred entry is at A7.
    Airport forks;
    forks.nodes={{1,{0,0}},{2,{0,240}},{3,{150,0}},{4,{150,240}}};
    forks.edges={{1,2,false,false,"A"},{1,3,false,false,"A7"},{2,4,false,false,"A8"}};
    forks.runways={{"36","18",{150,0},{150,1000},45}};
    paint_join(forks,forks.nodes.at(2),forks.nodes.at(1),forks.nodes.at(3));
    paint_join(forks,forks.nodes.at(1),forks.nodes.at(2),forks.nodes.at(4));
    const Vec2 between{0,90};
    const auto north=make_route_plan(forks,"PPOS ... RW36",between,true,false,0);
    const auto south=make_route_plan(forks,"PPOS ... RW36",between,true,false,180);
    verify(north.expanded_input=="PPOS A A8 RW36"&&south.expanded_input=="PPOS A A7 RW36",
        "heading takes priority over a nearer entry behind PPOS");
    verify(make_route_plan(forks,north.expanded_input,between,false,false,0)&&
        !make_route_plan(forks,south.expanded_input,between,false,false,0),
        "replaying the explicit route respects the first leg direction");
    verify(!make_route_plan(route,"PPOS ... A A1 RW02L",Vec2{100,0},true,false,270),
        "an empty initial gap cannot bypass heading at a junction");
    const auto partial=make_route_plan(route,"512 L1...A1 RW02L",std::nullopt,true);
    verify(partial.expanded_input=="512 L1 A A1 RW02L","planning keeps explicitly supplied stands, taxiways and runway");
    verify(!make_route_plan(p,"PPOS ... C",Vec2{150,50},true)&&
        !make_route_plan(route,"PPOS ... RW02L",Vec2{60,8}),"planning respects one-way edges and requires the Plan action");
    Airport entries;
    entries.runways={{"02L","20R",{0,0},{0,500},45}};
    entries.nodes={{1,{80,300}},{2,{45,300}},{3,{0,300}},{4,{45,20}},{5,{0,20}}};
    entries.edges={{1,2,false,true,"LINK"},{2,3,false,true,"FAR"},
        {2,4,false,true,"PAR"},{4,5,false,true,"END"}};
    paint_join(entries,entries.nodes.at(1),entries.nodes.at(2),entries.nodes.at(4));
    paint_join(entries,entries.nodes.at(2),entries.nodes.at(4),entries.nodes.at(5));
    const auto near_threshold=make_route_plan(entries,"PPOS ... RW02L",Vec2{80,300},true);
    verify(near_threshold.expanded_input=="PPOS LINK PAR END RW02L",
        "planning prefers the entry at the named runway end over a shorter taxi");
    const auto specified=make_route_plan(entries,"PPOS LINK FAR RW02L",Vec2{80,300});
    verify(specified&&specified.navigation_points.back().y==300,"an explicitly named runway entry stays on the requested taxiway");
    std::swap(entries.edges.back().a,entries.edges.back().b);
    const auto reachable=make_route_plan(entries,"PPOS ... RW02L",Vec2{80,300},true);
    verify(reachable.expanded_input=="PPOS LINK FAR RW02L","planning uses a farther entry when a one-way edge blocks the closest one");
    std::swap(entries.edges.back().a,entries.edges.back().b);
    entries.nodes.at(4).y=95;
    entries.edges.back().oneway=false;
    entries.markings.pop_back();
    paint_join(entries,entries.nodes.at(2),entries.nodes.at(4),entries.nodes.at(5));
    const auto normal_entry=make_route_plan(entries,"PPOS ... RW02L",Vec2{80,300},true);
    verify(normal_entry.expanded_input=="PPOS LINK FAR RW02L",
        "planning prefers an ordinary entry over a closer, two-way suspected rapid exit");
    verify(make_route_plan(entries,"PPOS LINK PAR END RW02L",Vec2{80,300})&&
        suspected_rapid_exit(entries.runways,entries.nodes.at(4),entries.nodes.at(5)),
        "a manually specified suspected rapid exit remains available in the legal direction");
    std::swap(entries.edges[1].a,entries.edges[1].b);
    const auto rapid_fallback=make_route_plan(entries,"PPOS ... RW02L",Vec2{80,300},true);
    verify(rapid_fallback.expanded_input=="PPOS LINK PAR END RW02L",
        "planning can use a suspected rapid exit when no ordinary route is reachable");

    scenario("route/prefer-long-straight");
    Airport straights;
    straights.nodes={{1,{-100,0}},{2,{0,0}},{3,{300,0}},{4,{400,0}}};
    straights.edges={{1,2,false,true,"START"},{3,4,false,true,"END"}};
    auto add_branch=[&](const char* name,std::initializer_list<Vec2> points) {
        int previous=2;
        for(Vec2 point:points) {
            const int next=static_cast<int>(straights.nodes.size())+1;
            straights.nodes.emplace(next,point);
            straights.edges.push_back({previous,next,false,true,name});
            previous=next;
        }
        straights.edges.push_back({previous,3,false,true,name});
    };
    add_branch("SHORT",{{40,0},{60,20},{80,0},{100,0},{120,20},{140,0},{160,0},{180,20},{200,0}});
    add_branch("LONG",{{30,0},{30,40},{270,40},{270,0}});
    const auto shorter=make_route_plan(straights,"START SHORT END");
    const auto straighter=make_route_plan(straights,"START LONG END");
    const auto preferred=make_route_plan(straights,"START ... END",std::nullopt,true);
    verify(shorter&&straighter&&shorter.metres<straighter.metres&&
        preferred.expanded_input=="START LONG END","a longer straight leg can outweigh a small distance saving with repeated turns");

    scenario("route/painted-centerline");
    std::istringstream apt_paint("1 0 0 0 TEST Test\n"
        "100 45 1 0 0.25 1 1 0 09 30.0 120.0 0 0 0 0 0 0 27 30.0 120.035 0 0 0 0 0 0\n"
        "120 Taxiway centerline\n111 30.0 120.0 1\n112 30.0 120.0001 30.00005 120.00013 1\n115 30.0001 120.0002\n99\n");
    const auto paint=read_airport(apt_paint).markings;
    verify(paint.size()==2&&paint[0].points[11].y<0&&paint[1].points[1].y>0,"apt.dat stores the outgoing paint control point");
    std::istringstream apt_split_paint("1 0 0 0 TEST Test\n"
        "100 45 1 0 0.25 1 1 0 09 30.0 120.0 0 0 0 0 0 0 27 30.0 120.035 0 0 0 0 0 0\n"
        "120 Split taxiway centerline\n111 30.0 120.0 60\n"
        "112 30.0 120.0001 30.00005 120.00013 60\n111 30.0 120.0001 60\n"
        "112 30.0 120.0001 30.000025 120.00019 60\n115 30.0001 120.0002\n99\n");
    const auto split_paint=read_airport(apt_split_paint).markings;
    verify(split_paint.size()==2&&length(split_paint[0].points.back()-split_paint[1].points.front())<1e-6&&
        split_paint[0].points[11].y<0&&split_paint[1].points[1].y>0,"split paint controls belong to separate spans without spurious loops");
    Airport curved;curved.icao="ZTST";curved.nodes={{1,{0,0}},{2,{0,100}},{3,{100,100}}};
    curved.edges={{1,2,false,true,"A"},{2,3,false,true,"B"}};
    curved.markings={{1,{{0,0},{0,100},{100,100}}}};
    verify(!make_route_plan(curved,"A-B")&&!make_route_plan(curved,"A ... B",std::nullopt,true),
        "a shared node and a painted right angle cannot authorize a taxiway change");
    std::vector<Vec2> centerline{{0,0},{0,75}};
    for(int i=1;i<=12;++i) {
        const double t=i/12.0;
        centerline.push_back({25*t*t,100-25*(1-t)*(1-t)});
    }
    centerline.push_back({100,100});
    curved.markings={{1,centerline},{3,{{0,0},{0,100},{100,100}}},{1,{{0,50},{-10,112}}}};
    r=make_route_plan(curved,"A-B");
    verify(r&&r.follows_markings&&r.points.size()>8&&r.metres<200&&
        length(r.points.front()-Vec2{0,0})<1e-9&&length(r.points.back()-Vec2{100,100})<1e-9,"route matches ordered painted geometry and preserves its endpoints");
    verify(!make_route_plan(curved,"B-A"),"paint cannot bypass directed taxiway connectivity");
    curved.runways={{"09","27",{100,-300},{100,300},45}};
    centerline.back()={75,100};
    curved.markings={{1,centerline},{1,{{75,100},{85,103},{100,112}}},{1,{{75,100},{85,97},{100,88}}}};
    r=make_route_plan(curved,"A-B-RW09");
    verify(r&&r.follows_markings&&length(r.points[r.points.size()-2]-Vec2{75,100})<1e-6&&
        length(r.points.back()-Vec2{100,100})<1e-6,"runway approach keeps the original endpoint at a marking fork");
    curved.nodes[1]={0,-400};curved.nodes[3]={400,100};
    centerline.front()={0,60};centerline.back()={40,100};curved.markings={{1,centerline}};
    r=make_route_plan(curved,"A-B");
    verify(r&&r.follows_markings&&r.points.size()>8&&r.points.front().y==-400&&r.points.back().x==400,
        "local corners still match when the long approaches have no paint");

    scenario("route/wide-painted-junction");
    Airport wide;
    const Vec2 direction{std::sqrt(.75),-.5};
    wide.nodes={{1,{0,-170}},{2,{0,-70}},{3,{0,0}},{4,direction*65},{5,direction*170}};
    wide.edges={{1,2,false,true,"F"},{2,3,false,true,"F"},
        {3,4,false,true,"P2"},{4,5,false,true,"P2"}};
    std::vector<Vec2> wide_paint{{0,-170}};
    for(int i=0;i<=24;++i) {
        const double t=i/24.0,v=1-t;
        wide_paint.push_back(Vec2{0,-65}*(v*v)+direction*(65*t*t));
    }
    wide_paint.push_back(direction*170);
    wide.markings={{60,wide_paint}};
    const auto wide_position=wide.nodes.at(1);
    const auto wide_draft=make_route_plan(wide,"PPOS F ... P2",wide_position,true);
    const auto wide_route=make_route_plan(wide,wide_draft.expanded_input,wide_position);
    verify(wide_draft.expanded_input=="PPOS F P2"&&wide_route&&wide_route.follows_markings&&
        wide_route.metres<260&&std::all_of(wide_route.points.begin(),wide_route.points.end(),
            [](Vec2 p){return length(p)>16;}),"a wide connector bypasses the shared graph node in both Plan and Apply");
    wide.markings={{60,{{0,-170},{0,0},direction*170}}};
    verify(!make_route_plan(wide,"PPOS F P2",wide_position),
        "a large search window cannot authorize a painted hard corner");

    scenario("route/graph-chord-at-painted-bend");
    Airport bend;
    std::vector<Vec2> bend_paint{{0,0}};
    for(int degrees=6;degrees<=36;degrees+=6) {
        const double heading=degrees*pi/180;
        bend_paint.push_back(bend_paint.back()-Vec2{std::cos(heading),std::sin(heading)}*6);
    }
    std::reverse(bend_paint.begin(),bend_paint.end());
    bend_paint.push_back({80,0});
    bend.nodes={{1,bend_paint.front()},{2,{0,0}},{3,bend_paint.back()}};
    bend.edges={{1,2,false,false,"K1"},{2,3,false,false,"K"}};
    bend.markings={{60,bend_paint}};
    const auto bend_position=bend.nodes.at(1);
    const auto bend_draft=make_route_plan(bend,"PPOS ... K",bend_position,true);
    verify(bend_draft.expanded_input=="PPOS K1 K"&&make_route_plan(bend,bend_draft.expanded_input,bend_position),
        "a continuous painted bend is usable when its tangent differs from the graph chord");
    bend.markings={{60,{bend.nodes.at(1),bend.nodes.at(2),bend.nodes.at(3)}}};
    verify(!make_route_plan(bend,"PPOS K1 K",bend_position),
        "the same graph chord cannot authorize a hard corner in the paint");

    scenario("route/paint-crossing-and-offset-seam");
    Airport crossing;
    crossing.markings={{60,{{-55,0},{0,0}}},{60,{{0,.3},{55,.3}}},
        {60,{{0,-55},{0,55}}}};
    const std::vector<Vec2> across{{-55,0},{55,.3}};
    const auto seam=match_taxi_centerline_span(crossing,across,false);
    verify(seam.size()>=2&&seam.front().x<-50&&seam.back().x>50,
        "a slightly offset tangent continuation remains connected");
    bool forward=true;
    for(size_t i=1;i<seam.size();++i) {
        const auto d=seam[i]-seam[i-1];
        forward&=d.x>0&&std::abs(d.y)<.12*d.x;
    }
    verify(forward,"a sub-metre paint seam does not add a lateral steering step");
    verify(match_taxi_centerline_span(crossing,{{-55,0},{0,0},{0,55}},false).empty()&&
        match_taxi_centerline_span(crossing,{{0,55},{0,0},{-55,0}},false).empty(),
        "perpendicular paint cannot provide a turn even when an endpoint lies on the crossing");

    scenario("route/strict-wide-painted-loop");
    const std::vector<Vec2> circuit{{0,0},{0,100},{100,100},{100,0},{0,0}};
    curved.markings={{60,circuit}};
    const auto marked=match_taxi_centerline_span(curved,circuit,false);
    double matched_length=0;
    for(size_t i=1;i<marked.size();++i)matched_length+=length(marked[i]-marked[i-1]);
    verify(matched_length>370&&matched_length<402,"wide painted centerline covers the entire circuit, including the repeated start station");
    curved.markings={{60,{{0,0},{0,80}}},{60,{{100,80},{100,0},{0,0}}}};
    verify(match_taxi_centerline_span(curved,circuit,false).empty(),"strict execution cannot fill missing paint with navigation edges");

    scenario("route/auto-taxi-speed-and-stop");
    AutoTaxi taxi;
    const std::vector<Vec2> taxi_path{{0,0},{0,650},{400,650}};
    struct GroundPlant {double frame,spool,brake_lag,max_deceleration,steering_rate=45;bool matched=false;};
    for(const auto model:{GroundPlant{.025,1.25,.08,3.4},GroundPlant{.06,2.8,.3,1.1},
                          GroundPlant{.1,.7,.28,.85},GroundPlant{.1,1.25,.2,2.1,16.0,true}}) {
        const auto dt=model.frame;
        Vec2 taxi_pos{};
        double heading=0,speed=0,yaw=0,wheel=0,thrust=0,brake=0,peak_speed=0,peak_turn=0;
        int turn_direction=0,turn_reversals=0;
        verify(taxi.arm(taxi_path,taxi_pos,speed,model.matched),"auto taxi arms close to route origin");
        for(int frame=0;frame<18000&&taxi.state!=AutoTaxi::State::holding;++frame) {
            const auto control=taxi.update(taxi_pos,heading,yaw,speed,dt,15,60);
            thrust+=(control.throttle-thrust)*dt/model.spool;
            brake+=(control.brake-brake)*dt/model.brake_lag;
            speed=std::max(0.0,speed+(8*thrust-.045-model.max_deceleration*brake)*dt);
            wheel+=std::clamp(control.steering-wheel,-model.steering_rate*dt,model.steering_rate*dt);
            const double turn_rate=speed*std::tan(wheel*pi/180)/15*180/pi;
            yaw+=(turn_rate-yaw)*dt/.14;
            heading+=yaw*dt;
            taxi_pos=taxi_pos+Vec2{std::sin(heading*pi/180),std::cos(heading*pi/180)}*(speed*dt);
            peak_speed=std::max(peak_speed,speed);
            if(std::abs(yaw)>2||(taxi_pos.y>625&&taxi_pos.x<27))peak_turn=std::max(peak_turn,speed);
            if(std::abs(yaw)>3.5) {
                const int direction=yaw>0?1:-1;
                if(turn_direction&&turn_direction!=direction)++turn_reversals;
                turn_direction=direction;
            }
        }
        const auto peaks="; measured peaks "+std::to_string(peak_speed/kt)+" / "+std::to_string(peak_turn/kt)+" kt";
        verify(peak_speed<=30*kt&&peak_speed>=20*kt&&peak_turn<=10*kt,"auto taxi obeys both speed caps with brake and engine lag"+peaks);
        if(model.matched)verify(turn_reversals<=1,"graph corner does not excite repeated yaw reversals with slow nose-wheel steering");
        verify(taxi.state==AutoTaxi::State::holding&&!taxi.fault&&taxi_pos.x>392&&taxi_pos.x<400,
            "auto taxi stops before the route endpoint and holds");
        verify(taxi.update(taxi_pos,heading,yaw,0,dt,15,60).brake==1,"stopped auto taxi holds the brakes");
    }
    verify(taxi.arm(taxi_path,{},0),"auto taxi can rearm after a stop");
    const auto interruption=taxi.update({26,10},0,0,5,.025,15,60);
    verify(taxi.fault&&taxi.state==AutoTaxi::State::stopping&&interruption.throttle==0&&interruption.brake==1,
        "auto taxi brakes if it departs the route corridor");

    scenario("route/auto-taxi-gentle-bend-speed");
    constexpr double gentle_radius=120,gentle_angle=8.5*pi/180,approach_speed=16*kt;
    std::vector<Vec2> gentle{{0,0},{0,300}};
    for(int i=1;i<=12;++i) {
        const auto angle=gentle_angle*i/12;
        gentle.push_back({gentle_radius*(1-std::cos(angle)),300+gentle_radius*std::sin(angle)});
    }
    gentle.push_back(gentle.back()+Vec2{std::sin(gentle_angle),std::cos(gentle_angle)}*300);
    verify(taxi.arm(gentle,{},approach_speed,true,0,true),"gentle painted curve is drivable");
    for(int y=0;y<=300;y+=2)taxi.update({0,double(y)},0,0,approach_speed,.1,15,60);
    for(int i=1;i<=12;++i) {
        const auto control=taxi.update(gentle[i+1],8.5*i/12,approach_speed/gentle_radius*180/pi,approach_speed,.1,15,60);
        verify(!control.turning&&control.target>12*kt&&control.target<=28*kt,"shallow bend is governed by curvature instead of the junction limit");
    }
    const auto offset_angle=11.8*pi/180;
    const auto offset=Vec2{std::sin(offset_angle),std::cos(offset_angle)}*78;
    const std::vector<Vec2> offset_track{{0,0},{0,300},Vec2{0,300}+offset,Vec2{0,600}+offset};
    verify(taxi.arm(offset_track,{},12*kt,true,0,true),"Z4-like offset curve can arm");
    for(int y=0;y<299;++y)taxi.update({0,double(y)},0,0,12*kt,.1,12,55);
    const auto correcting=taxi.update({0,300},0,2,12*kt,.1,12,55);
    verify(!correcting.turning&&correcting.target>10*kt,"preview steering does not relabel the Z4-like curve as a junction");

    scenario("route/auto-taxi-forward-capture");
    const std::vector<Vec2> ppos_path{{0,0},{16,0},{16,160}};
    Airport apron;
    apron.pavements={{1,{{{-10,-10},{30,-10},{30,170},{-10,170}}}}};
    const auto capture=plan_taxi_capture(apron,ppos_path,{},10);
    verify(capture&&capture->metres>16&&capture->track.size()>5&&length(capture->track.front())<1e-9&&
        length(capture->track.back()-ppos_path.back())<1e-9&&ppos_path.size()==3,"auto taxi constructs a separate forward approach");
    const auto capture_first=capture->track[1]-capture->track.front();
    verify(std::abs(std::atan2(capture_first.x,capture_first.y)*180/pi-10)<4,"approach starts along the aircraft heading");
    verify(taxi.arm(capture->track,{},0,true,capture->metres)&&taxi.joining(),"auto taxi arms on the approach");
    verify(taxi.update({},10,0,0,.025,15,60).target<=4*kt,"forward approach uses a low speed target");
    RoutePlan rolling_route;
    rolling_route.points={{0,0},{10,0},{10,160}};
    rolling_route.position_join_metres=10;
    rolling_route.painted_points={{10,0},{10,160}};
    const auto merge=capture_auto_taxi_route(apron,rolling_route,{},0,15*kt);
    verify(merge&&merge->metres>60&&taxi.arm(merge->track,{},15*kt,true,merge->metres,true,15.5*kt),
        "rolling taxi merges from ten metres off the centerline on a shallow curve");
    const auto initial=taxi.update({},0,0,15*kt,.025,15,60);
    verify(taxi.joining()&&initial.brake==0&&initial.steering>0&&initial.target>=15*kt,
        "a clear rolling merge starts steering without a low-speed brake pulse");
    rolling_route.painted_points={{10,0},{10,35}};
    verify(!capture_auto_taxi_route(apron,rolling_route,{},0,15*kt),
        "a short remaining centerline cannot accommodate a fast offset merge");
    apron.pavements={
        {1,{{{-10,-10},{3,-10},{3,170},{-10,170}}}},
        {1,{{{12,-10},{30,-10},{30,170},{12,170}}}},
    };
    verify(!plan_taxi_capture(apron,ppos_path,{},10),"forward approach cannot cut across unpaved ground");
    const std::vector<Vec2> listed_track{{0,0},{0,100},{0,200}};
    const auto suffix=taxi_route_suffix(listed_track,{0,140},0);
    const auto resume=plan_taxi_capture(Airport{},suffix,{0,140},0);
    verify(resume&&resume->track.size()==2&&resume->track.front().y==140&&resume->track.back().y==200,
        "auto taxi starts midway along a listed route without returning to its origin");
    verify(taxi_route_suffix(listed_track,{0,140},180).empty()&&
        taxi_route_suffix(listed_track,{20,140},0).empty()&&taxi_route_suffix(listed_track,{0,200},0).empty(),
        "auto taxi rejects the wrong heading, off-route position, and route endpoint");

    scenario("route/rolling-btv-exit-capture");
    const Runway landing{"18","36",{0,0},{0,2000},45};
    const std::vector<Vec2> painted_exit{{7.3,945},{9,955},{13.65,980},{19.76,1006},
        {27.58,1033},{38,1060},{50,1100},{64,1128}};
    verify(bool(btv_exit_capture(Airport{},painted_exit,landing,{0,965},0)),
        "rolling handoff can join the paint ahead of the aircraft before the runway edge");
    verify(!btv_exit_capture(Airport{},painted_exit,landing,{0,1035},0),
        "rolling handoff cannot join after passing the last on-runway paint");

    scenario("route/auto-taxi-n1-limit");
    for(const double idle:{22.0,29.0,32.0}) {
        TaxiN1Governor governor;governor.reset(idle);
        double fan=idle,peak=idle;
        std::array<double,10> commands{};
        for(size_t frame=0;frame<1300;++frame) {
            auto& delayed=commands[frame%commands.size()];
            const double thrust=delayed;
            delayed=governor.constrain(.22,fan,.025);
            const double steady=idle+120*thrust;
            fan+=(steady-fan)*.025/1.4;
            peak=std::max(peak,fan);
        }
        verify(peak>idle+.5&&peak<TaxiN1Governor::limit,"governor applies thrust without crossing 35 percent N1 in the lag model");
        verify(governor.constrain(.22,35,.025)==0,"governor demands idle at the N1 limit");
    }

    scenario("plan/crew-consultation-lifecycle");
    auto entry=[](const char* code,double lon){IndexEntry x;x.icao=code;x.lat=0;x.lon=lon;return x;};
    const std::vector<IndexEntry> db={entry("ORIG",0),entry("DEST",2),entry("OTHER",1)};
    FmsPlan fp;fp.observed=true;fp.origin.airport="ORIG";fp.destination.airport="DEST";PlanAirportSelection selection;
    verify(selection.select(db,fp,0,0,plan_enroute_phase("calibra",5))->icao=="ORIG"&&
           selection.select(db,fp,0,0,plan_enroute_phase("calibra",6))->icao=="DEST","short flight phase selects correct endpoint");
    selection.consult("DEST");verify(selection.select(db,fp,0,0,false)->icao=="DEST","crew destination preference survives automatic mode");
    selection.reset();fp.observed=false;verify(!selection.select(db,fp,0,0,true),"reset and unobserved plan cannot retain stale endpoints");
    scenario("plan/distance/300");verify(!plan_prefers_destination(false,true,300,100),"300 NM retains origin");
    scenario("plan/distance/350");verify(!plan_prefers_destination(false,true,350,100),"350 NM retains origin");
    scenario("plan/distance/50");verify(!plan_prefers_destination(false,false,351,50),"exactly 50 NM retains origin");
    scenario("plan/distance/above-50");verify(plan_prefers_destination(false,false,351,50.001),"beyond 50 NM selects destination");
    return 0;}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}}
