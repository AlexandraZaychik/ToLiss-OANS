#pragma once
#include "core.hpp"
#include <algorithm>
#include <cmath>

namespace oans {
struct TaxiControl {
    double steering=0,throttle=0,brake=0,target=0;
    bool turning=false;
};

class TaxiN1Governor {
    double previous_=0,rise_=0,throttle_=0;
public:
    static constexpr double limit=35;
    void reset(double n1) {*this={};previous_=n1;}

    double constrain(double requested,double n1,double elapsed) {
        const double dt=std::clamp(elapsed,.01,.15);
        const double trend=(n1-previous_)/dt;
        rise_+=std::min(1.0,dt*4)*(trend-rise_);
        previous_=n1;
        // Retain thrust margin for spool-up after the throttle starts closing.
        const double projected=n1+std::max(0.0,rise_);
        const double allowance=std::max(0.0,(limit-1.5-projected)*.04);
        // Ease off before the projected N1 ceiling starts clipping the command.
        const double target=std::min(requested,.8*allowance);
        throttle_=std::min({requested,allowance,
            throttle_+std::clamp(target-throttle_,-.05*dt,.03*dt)});
        return throttle_;
    }
};

class AutoTaxi {
    struct Leg {Vec2 start,dir;double length,station,limit,exit_speed=0;};
    static constexpr double planned_deceleration=.6; // m/s² available after the response delay.
    static constexpr double response_delay=1.0; // seconds of travel before braking takes effect.
    std::vector<Leg> legs_;
    size_t leg_=0;
    double progress_=0,end_=0,previous_speed_=0,acceleration_=0,throttle_=0,capture_end_=0,steering_=0;
    bool following_paint_=false,strict_paint_=false;
    Vec2 track_point(double station) const {
        station=std::clamp(station,0.0,end_);
        auto i=leg_;
        while(i>0&&legs_[i].station>station)--i;
        while(i+1<legs_.size()&&legs_[i+1].station<=station)++i;
        return legs_[i].start+legs_[i].dir*(station-legs_[i].station);
    }
    double track_heading(double station) const {
        const auto direction=track_point(station+1.5)-track_point(station-1.5);
        return std::atan2(direction.x,direction.y);
    }
    double track_curvature(double station) const {
        const auto before=std::max(0.0,station-3),after=std::min(end_,station+3);
        return std::remainder(track_heading(after)-track_heading(before),2*pi)/std::max(.01,after-before);
    }
public:
    enum class State {off,driving,stopping,holding};
    static constexpr double straight_limit=30*kt,turn_limit=10*kt,steering_rate=45;
    State state=State::off;
    bool fault=false;

    bool joining() const {return state==State::driving&&progress_<capture_end_;}

    template<typename IsOnPavement>
    bool track_on_pavement(IsOnPavement on_pavement) const {
        if(legs_.empty())return false;
        for(const auto& leg:legs_) {
            const auto samples=std::max(1,int(std::ceil(leg.length/2)));
            for(int i=0;i<=samples;++i)
                if(!on_pavement(leg.start+leg.dir*(leg.length*i/samples)))return false;
        }
        return true;
    }

    bool arm(const std::vector<Vec2>& route,Vec2 position,double speed,bool follows_markings=false,double capture_end=0,
        bool preserve_track=false,double capture_speed=4*kt) {
        *this={};
        if(route.size()<2||length(position-route.front())>18)return false;
        auto add=[&](Vec2 a,Vec2 b,double limit) {
            const double span=length(b-a);
            if(span<.01)return;
            const auto dir=(b-a)*(1/span);
            const auto slow=std::clamp(capture_end-end_,0.0,span);
            if(slow>.001){legs_.push_back({a,dir,slow,end_,std::min(limit,capture_speed)});end_+=slow;}
            if(span-slow>.001){legs_.push_back({a+dir*slow,dir,span-slow,end_,limit});end_+=span-slow;}
        };
        if(follows_markings) {
            // Preserve sampled paint curves. Fillet remaining sharp graph
            // corners in the steering track, without changing the displayed route.
            std::vector<Vec2> track{route.front()};
            for(size_t i=1;i+1<route.size();++i) {
                if(preserve_track){track.push_back(route[i]);continue;}
                const auto before=route[i]-route[i-1],after=route[i+1]-route[i];
                const auto a=length(before),b=length(after);
                if(a<8||b<8){track.push_back(route[i]);continue;}
                const auto in=before*(1/a),out=after*(1/b);
                const auto alignment=std::clamp(dot(in,out),-1.0,1.0);
                if(alignment<-.86)return false;
                if(alignment>.88){track.push_back(route[i]);continue;}
                const auto angle=std::acos(alignment),half=std::tan(angle*.5);
                const auto trim=std::min({24*half,.45*a,.45*b});
                const auto radius=trim/half;
                if(radius<8){track.push_back(route[i]);continue;}
                const auto enter=route[i]-in*trim;
                const auto side=std::copysign(1.0,in.x*out.y-in.y*out.x);
                const auto center=enter+Vec2{-in.y,in.x}*(side*radius);
                const auto r=enter-center;
                for(int k=0;k<16;++k) {
                    const auto t=side*angle*k/16;
                    track.push_back(center+Vec2{r.x*std::cos(t)-r.y*std::sin(t),r.x*std::sin(t)+r.y*std::cos(t)});
                }
                track.push_back(route[i]+out*trim);
            }
            track.push_back(route.back());
            std::vector<double> stations(track.size());
            for(size_t i=1;i<track.size();++i)stations[i]=stations[i-1]+length(track[i]-track[i-1]);
            auto point_at=[&](double metres) {
                if(metres<=0)return track.front();
                if(metres>=stations.back())return track.back();
                const auto i=static_cast<size_t>(std::upper_bound(stations.begin(),stations.end(),metres)-stations.begin());
                return track[i-1]+(track[i]-track[i-1])*((metres-stations[i-1])/(stations[i]-stations[i-1]));
            };
            auto course_at=[&](double metres) {
                const auto d=point_at(metres+2)-point_at(metres-2);
                return std::atan2(d.x,d.y);
            };
            std::vector<std::pair<double,double>> turns;
            double turn_start=0,turn_end=0,turn_change=0;
            auto finish_turn=[&] {
                if(std::abs(turn_change)>=16*pi/180) {
                    const auto begin=std::max(0.0,turn_start-20),stop=turn_end+4;
                    if(!turns.empty()&&begin<=turns.back().second)turns.back().second=stop;
                    else turns.push_back({begin,stop});
                }
                turn_change=0;
            };
            for(size_t i=1;i+1<track.size();++i) {
                const auto before=track[i]-track[i-1],after=track[i+1]-track[i];
                const double span=length(before)*length(after);
                if(span<1e-6)continue;
                const auto dot_product=dot(before,after),alignment=dot_product/span;
                if(alignment<-.86)return false;
                const auto change=std::atan2(before.x*after.y-before.y*after.x,dot_product);
                if(std::abs(change)<.4*pi/180)continue;
                if(turn_change*change<0||stations[i]-turn_end>35)finish_turn();
                if(turn_change==0)turn_start=stations[i];
                turn_end=stations[i];turn_change+=change;
            }
            finish_turn();
            size_t turn=0;
            for(size_t i=1;i<track.size();++i) {
                const auto from=stations[i-1],to=stations[i];
                for(double station=from;station<to;) {
                    while(turn<turns.size()&&turns[turn].second<=station)++turn;
                    const bool bending=turn<turns.size()&&turns[turn].first<=station;
                    const auto boundary=turn==turns.size()?to:std::min(to,bending?turns[turn].second:turns[turn].first);
                    const auto next=std::min(boundary,station+6);
                    const auto mid=(station+next)*.5;
                    const auto a=std::max(0.0,mid-6),b=std::min(stations.back(),mid+6);
                    const auto curvature=std::abs(std::remainder(course_at(b)-course_at(a),2*pi))/std::max(1.0,b-a);
                    // Gentle bends retain a curvature-dependent limit. The
                    // separate 10 kt turn cap is for sustained heading changes.
                    const auto gentle=std::clamp(std::sqrt(.72/std::max(curvature,1e-6)),8.5*kt,28*kt);
                    const auto d=(track[i]-track[i-1])*(1/(to-from));
                    add(track[i-1]+d*(station-from),track[i-1]+d*(next-from),bending?8.5*kt:gentle);
                    station=next;
                }
            }
        } else {
            Vec2 cursor=route.front();
            for(size_t i=1;i+1<route.size();++i) {
                const auto point=route[i],before=point-route[i-1],after=route[i+1]-point;
                const double a=length(before),b=length(after);
                if(a<.01||b<.01)continue;
                const auto incoming=before*(1/a),outgoing=after*(1/b);
                const double alignment=dot(incoming,outgoing);
                if(alignment<-.86)return false;
                if(alignment>.998)continue;
                const double trim=std::min({24.0,a*.35,b*.35});
                const auto enter=point-incoming*trim,exit=point+outgoing*trim;
                const auto approach=enter-incoming*std::min(18.0,length(enter-cursor));
                add(cursor,approach,28.0*kt);
                add(approach,enter,8.5*kt);
                cursor=enter;
                for(int sample=1;sample<=8;++sample) {
                    const double t=sample/8.0,v=1-t;
                    const auto next=enter*(v*v)+point*(2*v*t)+exit*(t*t);
                    add(cursor,next,8.5*kt);cursor=next;
                }
            }
            add(cursor,route.back(),28.0*kt);
        }
        if(legs_.empty()||end_<9)return false;
        // Brake to a point before the route end, with margin for the flight model.
        end_-=4;
        while(legs_.size()>1&&legs_.back().station>=end_)legs_.pop_back();
        legs_.back().length=end_-legs_.back().station;
        double next=0;
        for(auto i=legs_.rbegin();i!=legs_.rend();++i) {
            i->exit_speed=next;
            next=std::min(i->limit,std::sqrt(next*next+2*planned_deceleration*i->length));
        }
        previous_speed_=speed;following_paint_=follows_markings;strict_paint_=preserve_track;capture_end_=std::min(capture_end,end_);
        state=State::driving;
        return true;
    }

    void stop(bool failed=false) {state=State::stopping;fault=failed;}

    TaxiControl update(Vec2 position,double heading,double yaw_rate,double speed,double dt,double wheelbase,double max_steering,
        double speed_cap=straight_limit) {
        if(state==State::off)return {};
        if(state==State::driving) {
            // Advance leg by leg so a crossing farther along the route cannot steal progress.
            for(;leg_+1<legs_.size();++leg_) {
                const auto& leg=legs_[leg_];
                if(dot(position-leg.start,leg.dir)<leg.length)break;
                const auto end=leg.start+leg.dir*leg.length;
                if(length(position-end)>22)break;
            }
            const auto& leg=legs_[leg_];
            const double along=dot(position-leg.start,leg.dir);
            const auto nearest=leg.start+leg.dir*std::clamp(along,0.0,leg.length);
            const double deviation=length(position-nearest);
            progress_=std::max(progress_,leg.station+std::clamp(along,0.0,leg.length));
            const double remaining=end_-progress_;
            if(deviation>(strict_paint_?6:20))stop(true);
            else if(remaining<=1.2||remaining<=speed*.32)stop();
            else {
                constexpr double steer_delay=.85,heading_gain=1.85/6.5,cross_track_scale=13;
                const auto current=track_heading(progress_);
                const auto lead=std::min(remaining,std::clamp(speed*steer_delay,.2,3.5));
                const auto ahead=progress_+lead;
                const auto angle=heading*pi/180;
                const auto cross_track=dot(position-track_point(progress_),Vec2{std::cos(current),-std::sin(current)});
                const auto lateral=cross_track+lead*std::sin(angle-current);
                const auto course_error=std::remainder(angle-track_heading(ahead)+yaw_rate*pi/180*steer_delay,2*pi);
                // Curvature feed-forward steers the bend while yaw feedback
                // damps the transition onto the next straight.
                const auto correction=course_error+std::atan(lateral/cross_track_scale);
                const auto curvature=track_curvature(ahead);
                const auto steer=std::atan(wheelbase*(curvature-heading_gain*correction))*180/pi;
                const auto error=correction*180/pi;
                const double dt_ok=std::clamp(dt,.01,.15);
                const double observed_acceleration=(speed-previous_speed_)/dt_ok;
                acceleration_+=std::min(1.0,dt_ok*5)*(observed_acceleration-acceleration_);
                previous_speed_=speed;
                // Evaluate the backward braking envelope at the position and
                // speed reached during the actuator response interval.
                const double rise=std::max({0.0,acceleration_,observed_acceleration});
                const double predicted=speed+response_delay*rise;
                const auto brake_station=std::min(end_,progress_+response_delay*(speed+predicted)*.5);
                auto brake_leg=leg_;
                while(brake_leg+1<legs_.size()&&legs_[brake_leg+1].station<=brake_station)++brake_leg;
                const auto& constraint=legs_[brake_leg];
                const auto distance=std::max(0.0,constraint.station+constraint.length-brake_station);
                const auto envelope=std::min(constraint.limit,
                    std::sqrt(constraint.exit_speed*constraint.exit_speed+2*planned_deceleration*distance));
                const bool turning=leg.limit<=turn_limit;
                const bool recovering=std::abs(error)>14||(std::abs(error)>6&&
                    std::abs(yaw_rate-speed*track_curvature(progress_)*180/pi)>3.5);
                // Tracking errors can request a slower recovery, but they
                // must not retroactively relabel a gentle bend as a junction.
                const double attitude_limit=std::abs(error)>30?3*kt:turning?8.5*kt:recovering?12*kt:straight_limit;
                // Keep the default 2 kt margin below full braking, scaled for lower caps.
                // Leave leg limits intact because they also identify turns.
                const double cap=std::clamp(speed_cap,5*kt,straight_limit);
                const double target=std::min({leg.limit,envelope,attitude_limit,cap*28/30});
                const double hard_cap=turning?std::min(turn_limit,cap):cap;
                const double difference=target-predicted;
                const double desired_throttle=std::clamp(.06*difference,0.0,.22);
                throttle_+=std::clamp(desired_throttle-throttle_,-.05*dt_ok,.03*dt_ok);
                const double brake=std::clamp(-.9*difference,0.0,1.0);
                if(speed>=hard_cap||predicted>=hard_cap)throttle_=0;
                const double braking=speed>=hard_cap?1.0:brake;
                if(braking>0)throttle_=0;
                // Speed must enter the turning range before commanding a turn.
                const auto limit=following_paint_?std::min(max_steering,43.0):max_steering;
                const auto steering=std::clamp(steer,-limit,limit);
                const auto travel=(following_paint_?14.0:steering_rate)*dt_ok;
                steering_=turning&&speed>turn_limit?0.0:steering_+std::clamp(steering-steering_,-travel,travel);
                return {steering_,throttle_,braking,target,turning};
            }
        }
        const auto& last=legs_.back();
        if(leg_==legs_.size()-1&&dot(position-last.start,last.dir)>last.length+4)fault=true;
        if(speed<.15)state=State::holding;
        return {0,0,1,0};
    }
};
}
