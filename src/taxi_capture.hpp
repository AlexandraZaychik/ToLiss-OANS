#pragma once
#include "route_plan.hpp"
#include <algorithm>
#include <cmath>
#include <limits>

namespace oans {
struct TaxiCapture {
    std::vector<Vec2> track;
    double metres=0;
};

inline bool taxi_capture_on_pavement(const Airport& airport,Vec2 p) {
    if(airport.pavements.empty()||runway_at(airport,p,0))return true;
    for(const auto& pavement:airport.pavements) {
        bool inside=false;
        for(const auto& ring:pavement.rings) {
            if(ring.size()<3)continue;
            for(size_t i=0,j=ring.size()-1;i<ring.size();j=i++) {
                const auto a=ring[j],b=ring[i];
                if((a.y>p.y)!=(b.y>p.y)&&p.x<a.x+(b.x-a.x)*(p.y-a.y)/(b.y-a.y))inside=!inside;
            }
        }
        if(inside)return true;
    }
    return false;
}

// Resume a listed route at its nearest point. At a junction, prefer a nearby
// leg that follows ownship's heading so crossing segments do not send it back.
inline std::vector<Vec2> taxi_route_suffix(const std::vector<Vec2>& route,Vec2 position,double heading) {
    if(!std::isfinite(heading)||!std::isfinite(position.x)||!std::isfinite(position.y))return {};
    const auto angle=heading*pi/180;
    const Vec2 forward{std::sin(angle),std::cos(angle)};
    constexpr double max_offset=route_taxi_join_metres;
    double nearest=std::numeric_limits<double>::infinity();
    double best=nearest;
    size_t next=0;
    Vec2 projected;
    for(size_t i=1;i<route.size();++i) {
        const auto segment=route[i]-route[i-1];
        const auto span=length(segment);
        if(span<.01)continue;
        const auto tangent=segment*(1/span);
        const auto along=std::clamp(dot(position-route[i-1],tangent),0.0,span);
        const auto point=route[i-1]+tangent*along;
        const auto offset=length(position-point);
        nearest=std::min(nearest,offset);
        const auto alignment=dot(forward,tangent);
        if(offset>max_offset||alignment<.15||span-along<.01)continue;
        const auto score=offset+.5*(1-alignment);
        if(score>=best)continue;
        best=score;next=i;projected=point;
    }
    if(!next||length(position-projected)>nearest+1)return {};
    std::vector<Vec2> suffix{projected};
    suffix.insert(suffix.end(),route.begin()+next,route.end());
    return suffix;
}

// Build a private execution track. The route preview and the taxiway graph
// remain authoritative once the aircraft has merged onto the route.
inline std::optional<TaxiCapture> plan_taxi_capture(const Airport& airport,const std::vector<Vec2>& route,
    Vec2 position,double heading,double max_offset=route_taxi_join_metres,double stop_before=95,const Runway* capture_runway=nullptr) {
    constexpr double min_turn_radius=24;
    if(route.size()<2||!std::isfinite(heading)||!std::isfinite(position.x)||!std::isfinite(position.y)||
       length(position-route.front())>max_offset)return {};
    const auto angle=heading*pi/180;
    const Vec2 forward{std::sin(angle),std::cos(angle)};
    const auto first=route[1]-route[0];
    if(length(position-route.front())<1&&dot(first,forward)>=.985*length(first))return TaxiCapture{route};
    const auto cross=[](Vec2 a,Vec2 b){return a.x*b.y-a.y*b.x;};
    double station=0;
    for(size_t i=1;i<route.size()&&station<stop_before;++i) {
        const auto a=route[i-1],b=route[i],segment=b-a;
        const auto span=length(segment);
        if(span<.1)continue;
        const auto tangent=segment*(1/span);
        const auto available=std::min(span-1,stop_before-station);
        station+=span;
        if(dot(forward,tangent)<.15)continue;
        for(double along=1;along<=available;along+=2) {
            const auto join=a+tangent*along,delta=join-position;
            const auto separation=length(delta);
            if(separation<10||dot(delta,forward)<5||dot(delta,tangent)<6)continue;
            for(auto factor:{.33,.43,.24}) {
                const auto c1=position+forward*(separation*factor),c2=join-tangent*(separation*factor);
                const auto lateral=cross(tangent,delta),handle=cross(tangent,c1-position);
                if(!capture_runway&&(handle<std::min(0.0,lateral)-3||handle>std::max(0.0,lateral)+3))continue;
                TaxiCapture capture;capture.track.push_back(position);
                const int count=std::max(20,int(std::ceil(separation/1.5)));
                bool feasible=true;
                for(int k=0;k<=count;++k) {
                    const double t=double(k)/count,v=1-t;
                    const auto d=(c1-position)*(3*v*v)+(c2-c1)*(6*v*t)+(join-c2)*(3*t*t);
                    const auto dd=(c2-c1*2+position)*(6*v)+(join-c2*2+c1)*(6*t);
                    const double speed=length(d);
                    if(speed<1||dot(d,tangent)<.12*speed||dot(d,forward)<.12*speed||
                       std::abs(cross(d,dd))*min_turn_radius>speed*speed*speed) {feasible=false;break;}
                    if(k==0)continue;
                    const auto p=position*(v*v*v)+c1*(3*v*v*t)+c2*(3*v*t*t)+join*(t*t*t);
                    if(capture_runway) {
                        const auto at=capture_runway->station(p);
                        if(at.x<0||at.x>capture_runway->length()||std::abs(at.y)>capture_runway->width*.5) {
                            feasible=false;break;
                        }
                    } else if(!taxi_capture_on_pavement(airport,p)){feasible=false;break;}
                    capture.metres+=length(p-capture.track.back());capture.track.push_back(p);
                }
                if(!feasible)continue;
                capture.track.insert(capture.track.end(),route.begin()+i,route.end());
                return capture;
            }
        }
    }
    return {};
}

inline std::optional<TaxiCapture> capture_auto_taxi_route(const Airport& airport,const RoutePlan& draft,
    Vec2 position,double heading) {
    if(!draft)return {};
    const bool painted=draft.painted_points.size()>1;
    const auto& route=painted?draft.painted_points:draft.points;
    if(draft.position_join_metres) {
        if(!painted&&*draft.position_join_metres>route_taxi_join_metres)return {};
        return plan_taxi_capture(airport,route,position,heading,painted?55:route_taxi_join_metres);
    }
    const auto suffix=taxi_route_suffix(route,position,heading);
    if(auto capture=plan_taxi_capture(airport,suffix,position,heading))return capture;
    if(painted&&length(position-draft.navigation_points.front())<=route_taxi_join_metres)
        return plan_taxi_capture(airport,route,position,heading,55);
    return {};
}
}
