#pragma once
#include "core.hpp"
#include "taxi_centerline.hpp"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <limits>
#include <queue>
#include <set>
#include <tuple>

namespace oans {
struct RouteMessage {
    std::string english,chinese;
    const std::string& text(bool use_chinese) const {return use_chinese?chinese:english;}
};
struct RoutePlan {
    std::vector<Vec2> points;
    std::vector<Vec2> navigation_points;
    std::vector<Vec2> painted_points;
    std::string error;
    double metres=0;
    std::string start_stand,end_stand;
    std::string airport_icao,start_runway,first_taxiway,expanded_input;
    std::string error_chinese;
    std::optional<double> position_join_metres;
    bool follows_markings=false;
    bool ends_at_runway=false;
    // Junctions between distinct taxiway names in traversal order.
    std::vector<Vec2> taxiway_changes;
    explicit operator bool() const {return error.empty()&&points.size()>1;}
};
inline std::string route_key(std::string s) {
    for(char& c:s)c=char(std::toupper(static_cast<unsigned char>(c)));
    return s;
}
inline std::vector<std::string> route_tokens(const std::string& input) {
    std::vector<std::string> out;std::string token;
    auto flush=[&] {
        if(!token.empty()){out.push_back(route_key(token));token.clear();}
    };
    for(size_t i=0;i<input.size();++i) {
        const unsigned char c=input[i];
        if(c=='.'&&input.compare(i,3,"...")==0) {
            flush();
            out.emplace_back("...");
            i+=2;
        } else if(std::isspace(c)||c=='-'||c==','||c==';'||c=='/'||c=='>') {
            flush();
        } else token+=char(c);
    }
    flush();
    return out;
}
struct RouteInput {std::string icao,path,error,error_chinese;};
inline RouteInput parse_route_input(const std::string& input) {
    RouteInput out;out.path=input;
    const auto open=input.find('['),close=input.find(']');
    if(open==std::string::npos&&close==std::string::npos)return out;
    if(open==std::string::npos||close==std::string::npos||close<open||
       input.find('[',open+1)!=std::string::npos||input.find(']',close+1)!=std::string::npos) {
        out.error="Use one airport tag: [ICAO].";
        out.error_chinese="请使用一个机场标记：[ICAO]。";return out;
    }
    out.icao=route_key(input.substr(open+1,close-open-1));
    if(out.icao.size()!=4||!std::all_of(out.icao.begin(),out.icao.end(),[](unsigned char c){return std::isalnum(c)!=0;})) {
        out.error="Airport tag must contain a four-character ICAO.";
        out.error_chinese="机场标记须包含四位 ICAO 代码。";return out;
    }
    out.path=input.substr(0,open)+" "+input.substr(close+1);
    return out;
}
inline bool suspected_rapid_exit(const std::vector<Runway>& runways,Vec2 a,Vec2 b) {
    for(const auto& runway:runways) {
        const auto from=runway.station(a),to=runway.station(b);
        const double lateral_limit=runway.width*.5+5;
        const double end_limit=runway.length()+5;
        const auto inside=[&](Vec2 point) {
            return std::abs(point.y)<=lateral_limit&&point.x>=-5&&point.x<=end_limit;
        };
        const bool from_inside=inside(from);
        if(from_inside==inside(to))continue;
        const auto inner=from_inside?from:to,outer=from_inside?to:from;
        if(std::abs(outer.y)<=lateral_limit)continue;
        const auto side=std::copysign(lateral_limit,outer.y);
        const auto crossing=inner.x+(outer.x-inner.x)*(side-inner.y)/(outer.y-inner.y);
        if(crossing<-5||crossing>end_limit)continue;
        // Check the angle against either runway direction. Use the connecting
        // segment itself so the rest of the named taxiway stays available.
        const auto direction=to-from;
        const auto angle=std::atan2(std::abs(direction.y),std::abs(direction.x))*180/pi;
        if(angle>=25&&angle<=45)return true;
    }
    return false;
}
// Search a layered directed graph. Each stage follows the named taxiway, or any
// writable taxiway name for a gap. Stages meet only at a shared apt.dat node.
inline constexpr double route_ppos_max_join_metres=150;
inline constexpr double route_taxi_join_metres=18;
inline constexpr double route_forward_alignment=.15;
inline RoutePlan make_route_plan(const Airport& airport,const std::string& input,
    std::optional<Vec2> position=std::nullopt,bool expand_gaps=false,bool resume_named_start=false,
    std::optional<double> heading_deg=std::nullopt,std::optional<double> ground_speed_mps=std::nullopt,
    char minimum_class=0) {
    RoutePlan result;const auto parsed=parse_route_input(input);auto tokens=route_tokens(parsed.path);
    auto fail=[&](RouteMessage why){result.error=std::move(why.english);result.error_chinese=std::move(why.chinese);return result;};
    if(!parsed.error.empty())return fail({parsed.error,parsed.error_chinese});
    if(!parsed.icao.empty()&&parsed.icao!=route_key(airport.icao))
        return fail({"Airport tag does not match loaded airport: "+parsed.icao,"机场标记与当前机场不符："+parsed.icao});
    if(tokens.empty())return fail({"Enter a stand / taxiway / RWxx route.","请输入机位 / 滑行道 / RWxx 格式的路线。"});
    if(tokens.size()>64)return fail({"Too many route items (maximum 64).","路线项目过多，最多 64 项。"});
    const std::string gap="...";
    const bool has_gap=std::find(tokens.begin(),tokens.end(),gap)!=tokens.end();
    if(has_gap&&!expand_gaps)return fail({"Click Plan to fill in ... first.","请先点击「规划」补全 ...。"});
    if(expand_gaps&&(!has_gap||tokens.front()==gap||tokens.back()==gap))
        return fail({"Put ... between route items, for example PPOS ... RW20L.","请在路线项目之间输入 ...，例如 PPOS ... RW20L。"});
    const auto first_item=tokens.front(),last_item=tokens.back();
    const bool ppos_requested=tokens.front()=="PPOS";
    if(std::find(tokens.begin()+1,tokens.end(),"PPOS")!=tokens.end())
        return fail({"PPOS can only be the first route item.","PPOS 只能用作路线起点。"});
    struct Endpoint {const Stand* stand=nullptr;const Runway* runway=nullptr;};
    auto endpoint=[&](const std::string& token,Endpoint& ep)->RouteMessage {
        if(token.rfind("RW",0)==0) {
            const auto name=token.substr(token.rfind("RWY",0)==0?3:2);
            for(const auto& r:airport.runways)if(route_key(r.name)==name){ep.runway=&r;return {};}
            return {"Unknown runway: "+token,"找不到跑道："+token};
        }
        // Prefer full/existing simplified matches. Only then try a substring.
        for(int pass=0;pass<2;++pass) {
            if(pass==1&&std::any_of(airport.edges.begin(),airport.edges.end(),[&](const Edge& e){return !e.runway&&route_key(e.name)==token;}))break;
            for(const auto& s:airport.stands) {
                const auto name=route_key(s.name);
                const bool match=pass==0?(name==token||route_key(stand_name(s.name))==token):name.find(token)!=std::string::npos;
                if(!match)continue;
                if(ep.stand)return {"Ambiguous stand: "+token,"匹配到多个机位："+token};
                ep.stand=&s;
            }
            if(ep.stand)break;
        }
        return {};
    };
    Endpoint start,end;
    // Keep PPOS in the expanded text so a later replay after pushback
    // resolves the live position again, even with duplicate stand names.
    if(ppos_requested) {
        if(!position||!std::isfinite(position->x)||!std::isfinite(position->y))
            return fail({"Current aircraft position is not available yet.","当前位置尚未可用，请稍后重试。"});
        if(ground_speed_mps&&*ground_speed_mps>=0&&*ground_speed_mps<.15)
            start.stand=stand_at(airport,*position);
    } else {
        auto error=endpoint(tokens.front(),start);if(!error.english.empty())return fail(std::move(error));
    }
    const bool from_ppos=ppos_requested&&!start.stand;
    if(tokens.size()>1){auto error=endpoint(tokens.back(),end);if(!error.english.empty())return fail(std::move(error));}
    if(start.stand)result.start_stand=start.stand->name;
    if(end.stand)result.end_stand=end.stand->name;
    if(from_ppos||start.stand||start.runway)tokens.erase(tokens.begin());
    if((end.stand||end.runway)&&!tokens.empty())tokens.pop_back();
    if(tokens.empty())return fail({"Include at least one named taxiway.","请至少输入一条有名称的滑行道。"});
    result.airport_icao=route_key(airport.icao);
    if(start.runway)result.start_runway=route_key(start.runway->name);
    result.first_taxiway=tokens.front();
    // Endpoints join the nearest point on the specified taxiway, including the
    // interior of an edge. Split that edge locally so routing still obeys its
    // connectivity and direction; never move the airport's actual nodes.
    std::vector<std::string> names;
    names.reserve(airport.edges.size());
    for(const auto& edge:airport.edges) {
        auto name=route_key(edge.name);
        if(edge.max_class<minimum_class)name.clear();
        if(expand_gaps&&(name.empty()||name==gap||name=="PPOS"||name.find_first_of("[]")!=std::string::npos||
            !std::all_of(name.begin(),name.end(),[](unsigned char c){return c>=33&&c<127;})||
            route_tokens(name)!=std::vector<std::string>{name}))name.clear();
        names.push_back(std::move(name));
    }
    const auto matches=[&](size_t edge,const std::string& token) {
        return !airport.edges[edge].runway&&(token==gap?!names[edge].empty():names[edge]==token);
    };
    // Mark the connected named branch, including portions that stop short of
    // the runway. An isolated edge with the same name is a separate branch.
    std::vector<bool> rapid_exit(airport.edges.size());
    std::map<std::pair<std::string,int>,std::vector<size_t>> named_legs;
    std::vector<size_t> rapid_branches;
    for(size_t i=0;i<airport.edges.size();++i) {
        const auto& edge=airport.edges[i];
        const auto a=airport.nodes.find(edge.a),b=airport.nodes.find(edge.b);
        if(edge.runway||names[i].empty()||a==airport.nodes.end()||b==airport.nodes.end())continue;
        named_legs[{names[i],edge.a}].push_back(i);
        named_legs[{names[i],edge.b}].push_back(i);
        if(suspected_rapid_exit(airport.runways,a->second,b->second)) {
            rapid_exit[i]=true;
            rapid_branches.push_back(i);
        }
    }
    for(size_t i=0;i<rapid_branches.size();++i) {
        const auto edge=rapid_branches[i];
        const auto& leg=airport.edges[edge];
        for(int node:{leg.a,leg.b})for(size_t next:named_legs.at({names[edge],node})) {
            if(rapid_exit[next])continue;
            rapid_exit[next]=true;
            rapid_branches.push_back(next);
        }
    }
    auto nodes=airport.nodes;
    std::map<size_t,std::vector<std::pair<double,int>>> cuts;
    int virtual_node=-1;
    auto attachment=[&](Vec2 point,const std::string& name,double max_distance,bool stand=false)->std::optional<int> {
        double best=std::numeric_limits<double>::infinity(),best_t=0;
        std::optional<size_t> selected;
        for(size_t i=0;i<airport.edges.size();++i) {
            const auto& e=airport.edges[i];
            if(!matches(i,name))continue;
            auto a=airport.nodes.find(e.a),b=airport.nodes.find(e.b);
            if(a==airport.nodes.end()||b==airport.nodes.end())continue;
            const auto d=b->second-a->second;const double squared=dot(d,d);
            if(squared<1e-12)continue;
            const double t=std::clamp(dot(point-a->second,d)/squared,0.0,1.0);
            const auto offset=a->second+d*t-point;
            const double distance=length(offset);
            if(distance>=best||distance>max_distance)continue;
            if(stand&&!airport.pavements.empty()) {
                // A nearby parallel taxiway may be across a grass island.
                // Check the entire stand connector, including both endpoints.
                const auto steps=std::max(1,int(std::ceil(distance)));
                bool paved=true;
                for(int step=0;step<=steps;++step) {
                    if(on_airport_pavement(airport,point+offset*(double(step)/steps)))continue;
                    paved=false;
                    break;
                }
                if(!paved)continue;
            }
            best=distance;best_t=t;selected=i;
        }
        if(!selected||best>max_distance)return {};
        const auto& edge=airport.edges[*selected];
        if(best_t<=1e-9)return edge.a;
        if(best_t>=1-1e-9)return edge.b;
        auto& splits=cuts[*selected];
        for(const auto& split:splits)if(std::abs(split.first-best_t)<1e-9)return split.second;
        while(nodes.count(virtual_node))--virtual_node;
        const int id=virtual_node--;
        nodes[id]=nodes.at(edge.a)+(nodes.at(edge.b)-nodes.at(edge.a))*best_t;
        splits.push_back({best_t,id});return id;
    };
    const double unrestricted=std::numeric_limits<double>::infinity();
    const bool resume=resume_named_start&&!start.stand&&!start.runway&&position&&
        std::isfinite(position->x)&&std::isfinite(position->y);
    const auto start_attachment=from_ppos?attachment(*position,tokens.front(),route_ppos_max_join_metres):
        resume?attachment(*position,tokens.front(),route_taxi_join_metres):
        start.stand?attachment(start.stand->pos,tokens.front(),unrestricted,true):std::nullopt;
    const bool from_position=(from_ppos||resume)&&start_attachment.has_value();
    std::optional<Vec2> forward;
    if(from_position&&heading_deg) {
        if(!std::isfinite(*heading_deg))
            return fail({"Aircraft heading unavailable.","当前机头方向不可用。"});
        const auto angle=*heading_deg*pi/180;
        forward=Vec2{std::sin(angle),std::cos(angle)};
    }
    if(from_position)result.position_join_metres=length(*position-nodes.at(*start_attachment));
    const auto end_attachment=end.stand?attachment(end.stand->pos,tokens.back(),unrestricted,true):std::nullopt;
    struct Arc {int to;double metres;size_t edge;};
    std::vector<std::map<int,std::vector<Arc>>> graphs(tokens.size());
    for(size_t stage=0;stage<tokens.size();++stage) {
        auto& graph=graphs[stage];
        for(size_t i=0;i<airport.edges.size();++i) {
            const auto& e=airport.edges[i];
            if(!matches(i,tokens[stage]))continue;
            auto a=airport.nodes.find(e.a),b=airport.nodes.find(e.b);
            if(a==airport.nodes.end()||b==airport.nodes.end())continue;
            double distance=length(b->second-a->second);if(distance<1e-6)continue;
            std::vector<std::pair<double,int>> splits{{0,e.a},{1,e.b}};
            if(cuts.count(i))splits.insert(splits.end(),cuts.at(i).begin(),cuts.at(i).end());
            std::sort(splits.begin(),splits.end());
            for(size_t j=1;j<splits.size();++j) {
                const int from=splits[j-1].second,to=splits[j].second;
                const auto from_point=nodes.at(from),to_point=nodes.at(to);
                const double metres=length(to_point-from_point);
                graph[from].push_back({to,metres,i});graph[to];
                if(!e.oneway)graph[to].push_back({from,metres,i});
            }
        }
        if(graph.empty()) {
            if(tokens[stage]==gap)return fail({"No named taxiways found for planning.","找不到可用于规划的有名称滑行道。"});
            if(minimum_class&&std::any_of(airport.edges.begin(),airport.edges.end(),[&](const Edge& e){
                return !e.runway&&e.max_class<minimum_class&&route_key(e.name)==tokens[stage];
            }))return fail({"Taxiway "+tokens[stage]+" requires class "+minimum_class+" or higher for this aircraft.",
                "滑行道 "+tokens[stage]+" 不符合本机要求，需 "+minimum_class+" 级或以上。"});
            return fail({"Unknown taxiway: "+tokens[stage],"找不到滑行道："+tokens[stage]});
        }
    }
    auto endpoint_nodes=[&](const Endpoint& ep,const std::map<int,std::vector<Arc>>& graph,std::optional<int> attachment) {
        std::set<int> candidates;
        if(ep.stand) {
            if(attachment)candidates.insert(*attachment);
        } else if(ep.runway) {
            // End at the runway boundary/centreline; do not invent a line to
            // the threshold or extend a taxi clearance along the runway.
            for(const auto& n:graph) {
                auto station=ep.runway->station(nodes.at(n.first));
                if(station.x>=-5&&station.x<=ep.runway->length()+5&&
                   std::abs(station.y)<=ep.runway->width*.5+5)candidates.insert(n.first);
            }
        } else for(const auto& n:graph)candidates.insert(n.first);
        return candidates;
    };
    if(from_ppos&&!start_attachment&&tokens.front()==gap)
        return fail({"Current position is too far from a named taxiway.","当前位置距离有名称的滑行道过远。"});
    if(from_ppos&&!start_attachment)
        return fail({"Current position is too far from taxiway "+tokens.front()+".","当前位置距离滑行道 "+tokens.front()+" 过远。"});
    const Stand* disconnected_stand=start.stand&&!start_attachment?start.stand:
        end.stand&&!end_attachment?end.stand:nullptr;
    if(disconnected_stand)
        return fail({"No paved connection between stand "+disconnected_stand->name+" and the route.",
            "机位 "+disconnected_stand->name+" 与路线之间没有连续的铺面接驳。"});
    auto starts=from_position?std::set<int>{*start_attachment}:endpoint_nodes(start,graphs.front(),start_attachment);
    const auto ends=endpoint_nodes(end,graphs.back(),end_attachment);
    if(starts.empty()||ends.empty())return fail({"Specified taxiway does not reach the runway.","指定的滑行道未连接到跑道。"});
    // Among routes with the fewest suspected rapid exits, prefer the entry
    // nearest the named runway end, then compare distance and turns.
    std::map<int,double> entry_distance;
    double nearest_entry=std::numeric_limits<double>::infinity();
    if(end.runway)for(int node:ends) {
        const auto distance=std::abs(end.runway->station(nodes.at(node)).x);
        entry_distance.emplace(node,distance);
        nearest_entry=std::min(nearest_entry,distance);
    }
    // Retain the incoming directed leg across stages so a shared node alone
    // cannot authorize a turn onto a different taxiway.
    const auto no_edge=airport.edges.size();
    using State=std::tuple<int,int,bool,int,size_t,std::optional<int>>;
    const double straight_alignment=std::cos(12*pi/180);
    struct Junction {std::vector<Vec2> paint;};
    std::map<std::tuple<int,int,int>,Junction> junctions;
    auto smooth_join=[&](int from,int at,int to,Vec2 in,Vec2 out,double alignment)->const Junction& {
        auto [it,inserted]=junctions.try_emplace(std::make_tuple(from,at,to));
        auto& junction=it->second;
        if(!inserted||alignment<=std::cos(150*pi/180))return junction;
        const auto vertex=nodes.at(at);
        junction.paint=smooth_taxi_marking(airport,vertex,in,out);
        // For an acute intersection, the paint can leave the incoming
        // taxiway well before the shared ATC node.
        if(junction.paint.empty()&&alignment<0) {
            junction.paint=smooth_taxi_marking(airport,vertex,in,out,90,90);
        }
        return junction;
    };
    using Cost=std::pair<int,double>; // Suspected rapid exit branches, then distance with turn penalties.
    using Item=std::pair<Cost,State>;
    struct Step {State from;const std::string* name;};
    std::map<State,Cost> costs;std::map<State,Step> previous;
    std::priority_queue<Item,std::vector<Item>,std::greater<Item>> queue;
    for(int node:starts){State s{0,node,false,node,no_edge,std::nullopt};costs[s]={};queue.push({{},s});}
    std::optional<State> goal;
    double goal_entry=std::numeric_limits<double>::infinity();
    auto relax=[&](State from,State to,Cost cost,const std::string* name=nullptr) {
        auto found=costs.find(to);
        if(found==costs.end()||cost<found->second) {
            costs[to]=cost;previous[to]={from,name};queue.push({cost,to});
        }
    };
    while(!queue.empty()) {
        const auto [cost,state]=queue.top();queue.pop();
        if(goal&&cost.first>costs.at(*goal).first)break;
        if(cost>costs.at(state))continue;
        auto [stage,node,used,incoming_node,incoming_edge,previous_turn_from]=state;
        const bool can_leave=used||tokens[stage]==gap;
        if(stage==int(tokens.size())-1&&can_leave&&ends.count(node)) {
            if(!end.runway){goal=state;break;}
            const auto distance=entry_distance.at(node);
            if(distance<goal_entry-1e-6) {
                goal=state;goal_entry=distance;
                if(distance<=nearest_entry+1e-6)break;
            }
        }
        for(auto arc:graphs[stage].at(node)) {
            // Stage changes at PPOS consume no distance. Check the first
            // actual leg even after skipping a gap or named stage.
            if(incoming_edge==no_edge&&forward&&
               dot(*forward,nodes.at(arc.to)-nodes.at(node))<route_forward_alignment*arc.metres)continue;
            if(incoming_edge!=no_edge&&arc.to==incoming_node)continue;
            const bool changing=incoming_edge!=no_edge&&names[incoming_edge]!=names[arc.edge];
            double turn_cost=0;
            std::optional<int> turn_from;
            if(incoming_edge!=no_edge) {
                const auto vertex=nodes.at(node),before=vertex-nodes.at(incoming_node);
                const auto in=before*(1/length(before)),out=(nodes.at(arc.to)-vertex)*(1/arc.metres);
                const auto alignment=std::clamp(dot(in,out),-1.0,1.0);
                if(alignment<straight_alignment) {
                    if(changing) {
                        const auto& turn=smooth_join(incoming_node,node,arc.to,in,out,alignment);
                        if(turn.paint.empty())continue;
                        if(previous_turn_from) {
                            const auto& prior=junctions.at({*previous_turn_from,incoming_node,node});
                            if(!adjacent_taxi_turns_join(prior.paint,turn.paint,nodes.at(incoming_node),vertex))continue;
                        }
                        turn_from=incoming_node;
                    }
                    // Metres of equivalent taxi distance. Each maneuver has
                    // a cost of its own, so several small turns add up.
                    turn_cost=55+45*std::acos(alignment)/(pi/2);
                }
            }
            const bool entering_rapid=rapid_exit[arc.edge]&&(incoming_edge==no_edge||changing);
            relax(state,{stage,arc.to,true,node,arc.edge,turn_from},{cost.first+entering_rapid,cost.second+arc.metres+turn_cost},
                tokens[stage]==gap?&names[arc.edge]:nullptr);
        }
        // PPOS may already be at the junction with the next named taxiway.
        if((can_leave||(from_position&&stage==0&&node==*start_attachment))&&stage+1<int(tokens.size())&&graphs[stage+1].count(node))
            relax(state,{stage+1,node,false,incoming_node,incoming_edge,previous_turn_from},cost);
    }
    if(!goal&&forward)return fail({"No forward route. Check heading, one-way links and turns.",
        "找不到可向前滑行的路线，请检查机头方向、单向限制和转弯连接。"});
    if(!goal)return fail({"No continuous route in this order. Check one-way links and smooth taxiway connections.",
        "按此顺序找不到连续路线，请检查单向限制及滑行道是否平滑衔接。"});
    std::vector<std::vector<std::string>> gap_names(tokens.size());
    std::vector<int> route_nodes;
    std::vector<bool> arrived_via_turn;
    for(State s=*goal;;) {
        const auto node=std::get<1>(s);
        Vec2 p=nodes.at(node);
        if(result.points.empty()||length(result.points.back()-p)>1e-6) {
            result.points.push_back(p);
            route_nodes.push_back(node);
            arrived_via_turn.push_back(std::get<5>(s).has_value());
        }
        const auto step=previous.find(s);
        if(step==previous.end())break;
        const auto edge=std::get<4>(s),prior_edge=std::get<4>(step->second.from);
        if(edge!=no_edge&&prior_edge!=no_edge&&names[edge]!=names[prior_edge])
            result.taxiway_changes.push_back(nodes.at(std::get<1>(step->second.from)));
        auto& filled=gap_names[std::get<0>(s)];
        if(step->second.name&&(filled.empty()||filled.back()!=*step->second.name))filled.push_back(*step->second.name);
        s=step->second.from;
    }
    if(expand_gaps) {
        std::vector<std::string> expanded;
        if(from_ppos||start.stand||start.runway)expanded.push_back(first_item);
        for(size_t stage=0;stage<tokens.size();++stage) {
            if(tokens[stage]!=gap){expanded.push_back(tokens[stage]);continue;}
            auto& filled=gap_names[stage];
            std::reverse(filled.begin(),filled.end());
            if(!expanded.empty()&&!filled.empty()&&expanded.back()==filled.front())filled.erase(filled.begin());
            if(stage+1<tokens.size()&&!filled.empty()&&filled.back()==tokens[stage+1])filled.pop_back();
            expanded.insert(expanded.end(),filled.begin(),filled.end());
        }
        if(end.stand||end.runway)expanded.push_back(last_item);
        if(expanded.size()>64)return fail({"Planned route exceeds 64 items.","规划结果超过 64 项。"});
        result.expanded_input=parsed.icao.empty()?"":"["+parsed.icao+"] ";
        for(size_t i=0;i<expanded.size();++i) {
            if(i>0)result.expanded_input+=' ';
            result.expanded_input+=expanded[i];
        }
        if(result.expanded_input.size()>512)
            return fail({"Planned route exceeds 512 characters.","规划结果超过 512 个字符。"});
        // The draft is replayed through the explicit-route parser before use.
        return result;
    }
    std::reverse(result.points.begin(),result.points.end());
    std::reverse(result.taxiway_changes.begin(),result.taxiway_changes.end());
    std::reverse(route_nodes.begin(),route_nodes.end());
    std::reverse(arrived_via_turn.begin(),arrived_via_turn.end());
    const auto start_point=from_position?position:start.stand?std::optional<Vec2>{start.stand->pos}:std::nullopt;
    const bool prepend_start=start_point&&length(result.points.front()-*start_point)>1e-6;
    if(prepend_start)
        result.points.insert(result.points.begin(),*start_point);
    if(end.stand&&length(result.points.back()-end.stand->pos)>1e-6)result.points.push_back(end.stand->pos);
    result.navigation_points=result.points;
    result.ends_at_runway=end.runway!=nullptr;
    const auto& nav=result.navigation_points;
    std::vector<Vec2> reference;
    size_t next=0;
    for(size_t i=1;i+1<route_nodes.size();++i) {
        // The successor state records the turn selected by the search. Keep
        // its paint even if the full route has gaps or short adjacent legs.
        if(!arrived_via_turn[i+1])continue;
        const auto found=junctions.find({route_nodes[i-1],route_nodes[i],route_nodes[i+1]});
        if(found==junctions.end()||found->second.paint.empty())continue;
        const auto& turn=found->second.paint;
        const auto at=i+size_t(prepend_start);
        const auto in=nav[at]-nav[at-1],out=nav[at+1]-nav[at];
        double lead=dot(nav[at]-turn.front(),in)/length(in);
        double tail=dot(turn.back()-nav[at],out)/length(out);
        size_t first=at,last=at+1;
        // Drop graph nodes between the paint's two tangent approaches.
        while(first>1) {
            lead-=length(nav[first]-nav[first-1]);
            if(lead<=0)break;
            const auto prior=nav[first-1]-nav[first-2];
            if(dot(prior,in)<.995*length(prior)*length(in))break;
            --first;
        }
        while(last+1<nav.size()) {
            tail-=length(nav[last]-nav[last-1]);
            if(tail<=0)break;
            const auto following=nav[last+1]-nav[last];
            if(dot(following,out)<.995*length(following)*length(out))break;
            ++last;
        }
        if(next<first)reference.insert(reference.end(),nav.begin()+next,nav.begin()+first);
        // An attachment or an earlier curve can already be on the approach.
        // Skip the overlap instead of sending the aircraft back along it.
        auto begin=turn.begin();
        while(begin+1!=turn.end()&&dot(*begin-reference.back(),*(begin+1)-*begin)<0)++begin;
        auto finish=turn.end();
        while(finish-begin>1&&dot(nav[last]-*(finish-1),*(finish-1)-*(finish-2))<0)--finish;
        reference.insert(reference.end(),begin,finish);
        next=std::max(next,last);
    }
    const bool used_painted_turn=next>0;
    reference.insert(reference.end(),nav.begin()+next,nav.end());
    result.painted_points=match_taxi_centerline_span(airport,reference,result.ends_at_runway);
    if(result.painted_points.size()>1) {
        result.points=result.painted_points;
        const auto start=result.navigation_points.front(),finish=result.navigation_points.back();
        // The ND ribbon includes the planned endpoints when the paint stops short.
        if(length(result.points.front()-start)>.025)result.points.insert(result.points.begin(),start);
        if(length(result.points.back()-finish)>.025)result.points.push_back(finish);
        result.follows_markings=true;
    } else if(auto corners=match_taxi_centerline_corners(airport,reference);!corners.empty()) {
        result.points=std::move(corners);
        result.follows_markings=true;
    } else if(used_painted_turn) {
        result.points=std::move(reference);
        result.follows_markings=true;
    }
    for(size_t i=1;i<result.points.size();++i)result.metres+=length(result.points[i]-result.points[i-1]);
    return result;
}
inline constexpr double route_half_width_m=10;
// Mitered strip: +/-10 metres from the centreline. Limit sharp corner spikes.
inline std::vector<std::array<Vec2,4>> route_ribbon(const std::vector<Vec2>& points) {
    std::vector<std::array<Vec2,4>> quads;if(points.size()<2)return quads;
    std::vector<Vec2> sides;
    for(size_t i=0;i<points.size();++i) {
        auto normal=[](Vec2 d){double n=length(d);return n>1e-9?Vec2{-d.y/n,d.x/n}:Vec2{};};
        auto a=normal(points[i?i:1]-points[i?i-1:0]);
        auto b=i+1<points.size()?normal(points[i+1]-points[i]):a;
        auto sum=a+b;double n=length(sum);
        if(n<1e-6)sides.push_back(b*route_half_width_m);
        else {sum=sum*(1/n);sides.push_back(sum*std::min(2*route_half_width_m,route_half_width_m/std::max(.001,dot(sum,b))));}
    }
    for(size_t i=1;i<points.size();++i)quads.push_back({points[i-1]+sides[i-1],points[i-1]-sides[i-1],points[i]-sides[i],points[i]+sides[i]});
    return quads;
}
}
