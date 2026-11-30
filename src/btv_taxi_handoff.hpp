#pragma once
#include "btv_target.hpp"
#include "route_plan.hpp"
#include "taxi_capture.hpp"

namespace oans {
inline bool btv_taxi_input_matches(const std::string& query,const std::array<std::string,3>& selection) {
    const auto parsed=parse_route_input(query);
    if(!parsed.error.empty()||(!parsed.icao.empty()&&parsed.icao!=selection[0]))return false;
    const auto tokens=route_tokens(parsed.path);
    return tokens.size()>=2&&tokens[1]==selection[2]&&
        (tokens[0]=="RW"+selection[1]||tokens[0]=="RWY"+selection[1]);
}

inline bool btv_taxi_route_matches(const RoutePlan& plan,const std::array<std::string,3>& selection) {
    return plan&&plan.airport_icao==selection[0]&&plan.start_runway==selection[1]&&plan.first_taxiway==selection[2];
}

inline std::vector<Vec2> btv_exit_track(const Airport& airport,const RoutePlan& plan,const Runway& runway,
                                       BtvTarget target) {
    auto navigation=plan.navigation_points;
    if(navigation.size()<2)return {};
    const auto axis=runway.axis();
    const double exit=target.station+btv_exit_lead_metres;
    const auto start=runway.station(navigation.front());
    if(std::abs(start.x-exit)>25||std::abs(start.y)>runway.width*.5+5)return {};
    const auto lead=runway.start+axis*std::max(0.0,exit-55);
    if(runway.station(lead).x<start.x-5)navigation.insert(navigation.begin(),lead);
    auto track=match_taxi_centerline_span(airport,navigation,plan.ends_at_runway,true);
    if(track.size()<2)return {};
    const auto entry=runway.station(track.front());
    // The matched paint may already be starting to diverge from the runway.
    // The aircraft itself still has a separate runway-centreline tolerance.
    if(std::abs(entry.y)>std::min(9.0,runway.width*.5)||entry.x<exit-80||entry.x>exit+12)return {};
    const auto direction=track[1]-track[0];
    if(dot(direction,axis)<.94*length(direction))return {};
    for(const auto& p:track) {
        const auto point=runway.station(p);
        if(std::abs(point.y)>=runway.width*.5+12)
            return std::abs(point.x-exit)<=100?std::move(track):std::vector<Vec2>{};
    }
    return {};
}

inline std::optional<TaxiCapture> btv_exit_capture(const Airport& airport,std::vector<Vec2> track,const Runway& runway,
                                                    Vec2 position,double heading) {
    if(track.size()<2)return {};
    const auto station=runway.station(position),entry=runway.station(track.front());
    if(station.x<0||station.x>runway.length()||std::abs(station.y)>std::min(6.0,runway.width*.5))return {};
    const auto axis=runway.axis();
    const auto runway_heading=std::atan2(axis.x,axis.y)*180/pi;
    if(std::abs(std::remainder(heading-runway_heading,360.0))>15)return {};
    // Follow the physical runway centreline up to the painted exit's forward lead-in.
    // Allow a forward join beyond the first matching paint sample, while the
    // yellow line is still inside the runway. The capture checks pavement and
    // minimum turn radius for the complete joining curve.
    if(station.x<entry.x-25) {
        const auto lead=runway.start+axis*(entry.x-24);
        const auto start=runway.start+axis*station.x;
        track.insert(track.begin(),{start,lead});
    }
    double join_distance=0;
    const double half_width=runway.width*.5;
    for(size_t i=1;i<track.size();++i) {
        const auto from=runway.station(track[i-1]),to=runway.station(track[i]);
        const auto distance=length(track[i]-track[i-1]);
        if(std::abs(to.y)>=half_width) {
            const double boundary=std::copysign(half_width,to.y);
            join_distance+=distance*std::clamp((boundary-from.y)/(to.y-from.y),0.0,1.0);
            break;
        }
        join_distance+=distance;
    }
    auto capture=plan_taxi_capture(airport,track,position,heading,55,join_distance,&runway);
    if(!capture)return {};
    capture->metres=0;
    for(size_t i=1;i<capture->track.size();++i) {
        capture->metres+=length(capture->track[i]-capture->track[i-1]);
        if(std::abs(runway.station(capture->track[i]).y)>=runway.width*.5+12)return capture;
    }
    return {};
}
}
