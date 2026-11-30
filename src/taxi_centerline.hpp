#pragma once
#include "core.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
#include <queue>

namespace oans {
inline std::vector<Vec2> taxi_match_reference(const std::vector<Vec2>& route) {
    if(route.size()<3)return route;
    std::vector<double> trim(route.size());
    for(size_t i=1;i+1<route.size();++i) {
        const auto before=route[i]-route[i-1],after=route[i+1]-route[i];
        const auto a=length(before),b=length(after);
        if(a>2&&b>2&&dot(before,after)<.95*a*b)trim[i]=std::min({42.0,.68*a,.68*b});
    }
    for(size_t i=1;i<route.size();++i) {
        const auto span=length(route[i]-route[i-1]),sum=trim[i-1]+trim[i];
        if(sum>span*.94){trim[i-1]*=span*.94/sum;trim[i]*=span*.94/sum;}
    }
    std::vector<Vec2> reference{route.front()};
    for(size_t i=1;i+1<route.size();++i) {
        if(trim[i]<1){reference.push_back(route[i]);continue;}
        const auto before=route[i]-route[i-1],after=route[i+1]-route[i];
        const auto a=route[i]-before*(trim[i]/length(before)),b=route[i]+after*(trim[i]/length(after));
        for(int k=0;k<=12;++k) {
            const auto t=k/12.0,v=1-t;
            reference.push_back(a*(v*v)+route[i]*(2*v*t)+b*(t*t));
        }
    }
    reference.push_back(route.back());
    return reference;
}

// The named, directed ATC route is authoritative. Use paint for its shape only.
inline std::vector<Vec2> match_taxi_centerline_span(const Airport& airport,const std::vector<Vec2>& navigation,bool runway_end,bool paint_only=false) {
    const double corridor=paint_only?24:16;
    constexpr double join=.85,step=.9;
    const auto route=paint_only?taxi_match_reference(navigation):navigation;
    if(route.size()<2||airport.markings.empty())return {};
    struct Reference {Vec2 start,dir;double station,span;};
    std::vector<Reference> refs;
    double total=0;
    Vec2 low=route.front(),high=low;
    for(size_t i=1;i<route.size();++i) {
        const auto p=route[i],d=p-route[i-1];const auto span=length(d);
        if(span>.001){refs.push_back({route[i-1],d*(1/span),total,span});total+=span;}
        low={std::min(low.x,p.x),std::min(low.y,p.y)};
        high={std::max(high.x,p.x),std::max(high.y,p.y)};
    }
    if(total<4)return {};
    struct Sample {Vec2 point;size_t line,first,last;};
    struct Projection {size_t sample;double station,offset;};
    std::vector<Sample> samples;
    std::vector<Projection> projections;
    std::vector<std::pair<size_t,size_t>> lines;
    using Cell=std::pair<int,int>;
    using Arc=std::pair<size_t,double>;
    auto cell=[](Vec2 p)->Cell{return {int(std::floor(p.x)),int(std::floor(p.y))};};
    std::map<Cell,std::vector<size_t>> grid,ends;
    std::vector<std::vector<Arc>> graph;
    auto edge=[&](size_t a,size_t b,double gap=0) {
        const auto& x=samples[a];const auto& y=samples[b];
        const double span=length(y.point-x.point);
        for(size_t i=x.first;i<x.last;++i)for(size_t j=y.first;j<y.last;++j) {
            const auto& p=projections[i];const auto& q=projections[j];
            const auto advance=q.station-p.station;
            // The same paint can be visited twice in an ordered route. An
            // adjacent sample cannot jump from the first visit to the last.
            if(paint_only&&std::abs(advance)>std::max(3.0,span*4))continue;
            const double offset=(p.offset+q.offset)*.5;
            const double cost=std::max(.01,span)*(1+offset*offset/110)+gap;
            if(advance>=-.45)graph[i].push_back({j,cost+3*std::max(0.0,-advance)});
            if(advance<=.45)graph[j].push_back({i,cost+3*std::max(0.0,advance)});
        }
    };
    auto sample=[&](Vec2 p) {
        const size_t id=samples.size(),first=projections.size();
        double station=0,best=std::numeric_limits<double>::infinity();
        if(p.x>=low.x-corridor&&p.x<=high.x+corridor&&p.y>=low.y-corridor&&p.y<=high.y+corridor) {
            for(const auto& leg:refs) {
                const auto delta=p-leg.start;
                const double along=std::clamp(dot(delta,leg.dir),0.0,leg.span);
                const auto offset=delta-leg.dir*along;
                const double squared=dot(offset,offset);
                if(paint_only&&squared<=corridor*corridor) {
                    const auto state=Projection{id,leg.station+along,std::sqrt(squared)};
                    // Consecutive reference legs may project onto the same vertex.
                    if(projections.size()>first&&std::abs(projections.back().station-state.station)<.05) {
                        if(state.offset<projections.back().offset)projections.back()=state;
                    } else projections.push_back(state);
                }
                if(squared<best){best=squared;station=leg.station+along;}
            }
        }
        if(!paint_only&&best<=corridor*corridor)projections.push_back({id,station,std::sqrt(best)});
        const auto last=projections.size();
        samples.push_back({p,lines.size(),first,last});graph.resize(last);
        if(last>first)grid[cell(p)].push_back(id);
        return id;
    };
    for(const auto& paint:airport.markings) {
        const bool centerline=paint.style==1||paint.style==7||paint.style==51||paint.style==57||
            (paint_only&&(paint.style==10||paint.style==11||paint.style==60||paint.style==61));
        if(!centerline||paint.points.size()<2)continue;
        const auto [left,right]=std::minmax_element(paint.points.begin(),paint.points.end(),[](Vec2 a,Vec2 b){return a.x<b.x;});
        const auto [bottom,top]=std::minmax_element(paint.points.begin(),paint.points.end(),[](Vec2 a,Vec2 b){return a.y<b.y;});
        if(right->x<low.x-corridor||left->x>high.x+corridor||top->y<low.y-corridor||bottom->y>high.y+corridor)continue;
        const auto start=sample(paint.points.front());
        for(size_t i=1;i<paint.points.size();++i) {
            const auto p=paint.points[i-1],delta=paint.points[i]-p;
            const auto span=length(delta);
            if(span<.001)continue;
            const int count=std::max(1,int(std::ceil(span/step)));
            for(int k=1;k<=count;++k) {
                const auto id=sample(p+delta*(double(k)/count));edge(id-1,id);
            }
        }
        const size_t last=samples.size()-1;
        lines.push_back({start,last});
        for(auto id:{start,last})if(samples[id].first<samples[id].last)ends[cell(samples[id].point)].push_back(id);
    }
    if(grid.empty())return {};
    auto nearby=[&](const auto& index,Vec2 p,const auto& visit) {
        const auto [x,y]=cell(p);
        for(int dx=-1;dx<=1;++dx)for(int dy=-1;dy<=1;++dy) {
            const auto it=index.find({x+dx,y+dy});
            if(it!=index.end())for(auto id:it->second)if(length(samples[id].point-p)<=join)visit(id);
        }
    };
    // Endpoints may join another marking. A mid-segment crossing alone
    // does not permit a change onto another painted line.
    for(const auto& entry:ends)for(auto id:entry.second)nearby(grid,samples[id].point,[&](size_t other) {
        if(samples[id].line!=samples[other].line)edge(id,other,.8);
    });
    if(paint_only)for(const auto& cell_samples:grid)for(auto id:cell_samples.second) {
        constexpr size_t overlap_samples=4;
        const auto& sample=samples[id];
        const auto [first,last]=lines[sample.line];
        if(id-first<overlap_samples||last-id<overlap_samples)continue;
        const auto before=samples[id-overlap_samples].point,after=samples[id+overlap_samples].point;
        nearby(grid,sample.point,[&](size_t other) {
            const auto& candidate=samples[other];
            if(other<=id||sample.line==candidate.line)return;
            const auto [a,b]=lines[candidate.line];
            if(other-a<overlap_samples||b-other<overlap_samples)return;
            const auto p=samples[other-overlap_samples].point,q=samples[other+overlap_samples].point;
            // The two painted traces must overlap on both sides of the join.
            // This also covers scenery with overlapping line fragments.
            constexpr double overlap_tolerance=1.35;
            if((length(p-before)<overlap_tolerance&&length(q-after)<overlap_tolerance)||
               (length(q-before)<overlap_tolerance&&length(p-after)<overlap_tolerance))
                edge(id,other,.8);
        });
    }

    const auto n=projections.size();
    const double inf=std::numeric_limits<double>::infinity();
    const double allowance=std::min(75.0,total*.27);
    const double end_allowance=paint_only?std::min(allowance,18.0):allowance;
    std::vector<double> costs(n,inf);
    std::vector<size_t> previous(n,n);
    auto anchor_cost=[](double chain,double lateral){return 2*chain+4*lateral;};
    auto later=[](Arc a,Arc b){return a.second>b.second;};
    std::priority_queue<Arc,std::vector<Arc>,decltype(later)> queue(later);
    for(size_t i=0;i<n;++i)if(projections[i].station<=allowance&&projections[i].offset<=9) {
        costs[i]=anchor_cost(projections[i].station,projections[i].offset);queue.push({i,costs[i]});
    }
    size_t finish=n;double finish_cost=inf;
    while(!queue.empty()) {
        const auto [here,cost]=queue.top();queue.pop();
        if(cost>costs[here])continue;
        if(cost>=finish_cost)break;
        const auto remaining=total-projections[here].station;
        const double end_cost=cost+anchor_cost(remaining,projections[here].offset);
        if(remaining<=end_allowance&&projections[here].offset<=9&&end_cost<finish_cost) {finish=here;finish_cost=end_cost;}
        for(const auto& [next,w]:graph[here])if(cost+w<costs[next]) {
            costs[next]=cost+w;previous[next]=here;queue.push({next,cost+w});
        }
    }
    if(finish==n)return {};
    std::vector<size_t> path;
    for(auto i=finish;i!=n;i=previous[i])path.push_back(i);
    std::reverse(path.begin(),path.end());
    auto path_point=[&](size_t i){return samples[projections[path[i]].sample].point;};
    if(runway_end)for(size_t i=1;i<path.size();++i) {
        const auto& fork=projections[path[i]];
        const auto fork_point=path_point(i);
        if(fork.station<std::max(refs.back().station,total-75)||total-fork.station<4)continue;
        std::vector<Vec2> forward;
        nearby(ends,fork_point,[&](size_t id) {
            const auto [first,last]=lines[samples[id].line];
            auto cursor=id;
            while(length(samples[cursor].point-fork_point)<9) {
                if(id==first&&cursor<last)++cursor;
                else if(id==last&&cursor>first)--cursor;
                else break;
            }
            const auto d=samples[cursor].point-fork_point;
            const auto span=length(d);
            if(span>3&&dot(d,refs.back().dir)>.55*span)forward.push_back(d*(1/span));
        });
        const bool split=std::any_of(forward.begin(),forward.end(),[&](Vec2 a) {
            return std::any_of(forward.begin(),forward.end(),[&](Vec2 b){return dot(a,b)<.98;});
        });
        if(split){path.resize(i+1);break;}
    }
    const auto start=projections[path.front()].station,stop=projections[path.back()].station;
    if(stop-start<total*.4)return {};
    double painted_length=0;
    for(size_t i=1;i<path.size();++i)painted_length+=length(path_point(i)-path_point(i-1));
    if(painted_length>1.35*(stop-start)||(paint_only&&painted_length<.7*(stop-start)))return {};

    std::vector<Vec2> result;
    auto push=[&](Vec2 p){if(result.empty()||length(p-result.back())>.025)result.push_back(p);};
    push(route.front());
    for(const auto& ref:refs)if(ref.station<start-.05)push(ref.start);
    // Keep geometry points where the paint bends, while removing redundant
    // subdivisions created to connect the marking graph.
    std::vector<Vec2> geometry;
    for(size_t i=0;i<path.size();++i) {
        const auto p=path_point(i);
        if(!geometry.empty()&&length(p-geometry.back())<.05)continue;
        if(geometry.size()>1) {
            const auto a=geometry[geometry.size()-2],b=geometry.back();
            const auto d=p-a;const auto span=length(d);
            if(span>.05&&dot(b-a,d)>0&&dot(p-b,d)>0&&std::abs((b.x-a.x)*d.y-(b.y-a.y)*d.x)<.012*span)
                geometry.pop_back();
        }
        geometry.push_back(p);
    }
    if(paint_only)return geometry;
    for(auto p:geometry)push(p);
    for(const auto& ref:refs)if(ref.station>stop+.05)push(ref.start);
    push(route.back());
    return result;
}

inline std::vector<Vec2> match_taxi_centerline(const Airport& airport,const std::vector<Vec2>& route,bool runway_end) {
    if(airport.markings.empty()||route.size()<2)return {};
    auto continuous=match_taxi_centerline_span(airport,route,runway_end);
    if(!continuous.empty())return continuous;

    // Paint is occasionally missing between junctions. Independently fit
    // corners with reliable coverage and preserve the ATC path between them.
    std::vector<Vec2> partial{route.front()};
    bool matched=false;
    for(size_t i=1;i+1<route.size();++i) {
        const auto vertex=route[i],incoming=vertex-route[i-1],outgoing=route[i+1]-vertex;
        const auto a=length(incoming),b=length(outgoing);
        if(a>5&&b>5&&dot(incoming,outgoing)<.995*a*b) {
            const auto enter=vertex-incoming*std::min(.46,40/a);
            const auto exit=vertex+outgoing*std::min(.46,40/b);
            auto corner=match_taxi_centerline_span(airport,{enter,vertex,exit},false);
            if(!corner.empty()) {
                partial.insert(partial.end(),corner.begin(),corner.end());matched=true;
                continue;
            }
        }
        partial.push_back(vertex);
    }
    if(!matched)return {};
    partial.push_back(route.back());
    return partial;
}
}
