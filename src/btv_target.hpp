#pragma once
#include "core.hpp"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <set>
#include <string_view>

namespace oans {
inline constexpr int btv_exit_lead_metres=60,btv_exit_speed_knots=10;
struct BtvTarget {
    double station; // Metres along the landing direction from the physical runway start.
    double speed;   // Ground speed in m/s.
};
enum class BtvExitMatch { missing, ambiguous, found };
struct BtvExitResult {
    BtvExitMatch match=BtvExitMatch::missing;
    BtvTarget target{};
};

inline BtvExitResult btv_exit_target(const Airport& airport,const Runway& runway,std::string_view name) {
    const double runway_length=runway.length();
    const double inner=std::max(runway.width*.5,18.0);
    auto inside=[&](Vec2 p) {return std::abs(p.y)<inner&&p.x> -30&&p.x<runway_length+30;};
    auto named=[&](const Edge& edge) {
        return std::equal(edge.name.begin(),edge.name.end(),name.begin(),name.end(),
            [](unsigned char a,unsigned char b){return std::toupper(a)==std::toupper(b);});
    };
    std::set<int> named_nodes;
    for(const auto& edge:airport.edges)if(!edge.runway&&named(edge)) {
        named_nodes.insert(edge.a);named_nodes.insert(edge.b);
    }
    std::vector<double> exits;
    for(const auto& edge:airport.edges) {
        if(edge.runway||(!edge.name.empty()&&!named(edge)))continue;
        const auto a=airport.nodes.find(edge.a),b=airport.nodes.find(edge.b);
        if(a==airport.nodes.end()||b==airport.nodes.end())continue;
        const auto from=runway.station(a->second),to=runway.station(b->second);
        const bool from_inside=inside(from),to_inside=inside(to);
        if(from_inside==to_inside||(edge.oneway&&!from_inside))continue;
        const int outer_node=from_inside?edge.b:edge.a;
        if(edge.name.empty()&&!named_nodes.count(outer_node))continue;
        const auto inner_point=from_inside?from:to;
        const auto outer_point=from_inside?to:from;
        const auto direction=outer_point-inner_point;
        // Same directional exit criterion as A350 BTV's taxi-route resolver.
        if(std::abs(outer_point.y)<inner||std::atan2(std::abs(direction.y),direction.x)>115*pi/180)continue;
        if(inner_point.x-btv_exit_lead_metres<runway.displaced||inner_point.x>runway_length)continue;
        exits.push_back(inner_point.x);
    }
    if(exits.empty())return {};
    const auto [first,last]=std::minmax_element(exits.begin(),exits.end());
    // Merge adjacent connections to the same named exit, including exits on both sides.
    constexpr double duplicate_exit_tolerance=60;
    if(*last-*first>=duplicate_exit_tolerance)return {BtvExitMatch::ambiguous,{}};
    return {BtvExitMatch::found,{*first-btv_exit_lead_metres,btv_exit_speed_knots*kt}};
}
}
