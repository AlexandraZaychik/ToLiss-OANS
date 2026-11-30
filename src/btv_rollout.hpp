#pragma once
#include "btv_target.hpp"

namespace oans {
// Rollout feedback and deceleration limits adapted from A350 BTV 2.14.3 (MIT).
struct BtvRollout {
    enum class State { armed, touchdown, braking, complete, missed, disengaged };
    State state=State::armed;
    double pedal=0;

    void step(BtvTarget target,Vec2 position,double speed,double heading_error,double runway_length,
              double runway_width,bool main_ground,bool all_ground,bool spoilers,double friction,double dt) {
        if(!std::isfinite(dt)||dt<=0||dt>.5) {stop(State::disengaged);return;}
        if(!main_ground) {
            if(state==State::braking)stop(State::disengaged);
            else {state=State::armed;touchdown_time=0;}
            return;
        }
        if(position.x<0||position.x>runway_length||std::abs(position.y)>=runway_width/2||std::abs(heading_error)>20) {
            stop(State::disengaged);return;
        }
        const double remaining=target.station-position.x;
        if(remaining<=0&&speed>target.speed+.05*kt) target_missed=true;
        if(speed<=target.speed) {stop(target_missed?State::missed:State::complete);return;}
        if(remaining<=-btv_exit_lead_metres) {stop(State::missed);return;}
        if(state==State::armed) {
            state=State::touchdown;last_speed=speed;deceleration=0;
        }
        touchdown_time+=dt;
        const double measured=std::clamp((last_speed-speed)/dt,-5.0,10.0);
        last_speed=speed;
        deceleration+=dt/(.25+dt)*(measured-deceleration);
        if(!all_ground||!spoilers) {
            if(state==State::braking||touchdown_time>5)stop(State::disengaged);
            return;
        }

        const double nominal=friction>=4?1.0:friction>=1?1.3:1.5;
        const double max_decel=friction>=4?1.5:friction>=1?2.0:3.0;
        const double reserve=friction>=4?1.7:friction>=1?2.4:3.8;
        const double energy=std::max(0.0,speed*speed-target.speed*target.speed);
        const double required=energy/(2*std::max(remaining,1.0));
        if(state==State::touchdown) {
            // Start sooner on a short rollout, and allow for pedal ramp-up on a normal one.
            const double predicted=energy/(2*std::max(remaining-.5*speed,1.0));
            if(!((touchdown_time>=2&&predicted>=nominal)||(touchdown_time>=.8&&required>=.85*max_decel)))return;
            state=State::braking;
        }
        const double command=std::min(required,reserve);
        const double error=command-deceleration;
        const double candidate=integral+.20*error*dt;
        const double base=.08*command+.10*error;
        integral=std::clamp(candidate,0.0,std::clamp(1-base,0.0,1.0));
        const double demand=std::clamp(base+integral,0.0,1.0);
        pedal=std::clamp(demand,std::max(0.0,pedal-1.5*dt),std::min(1.0,pedal+.4*dt));
    }

private:
    double touchdown_time=0,last_speed=0,deceleration=0,integral=0;
    bool target_missed=false;
    void stop(State next) {state=next;pedal=0;}
};
}
