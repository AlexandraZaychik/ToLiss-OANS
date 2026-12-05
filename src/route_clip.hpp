#pragma once
#include "map_viewport.hpp"
#include <algorithm>

namespace oans {
// Reused on the render thread. The four viewport edges can add at most
// four vertices to the ribbon quad.
class RouteClipper {
    std::vector<Vec2> polygon_,scratch_;
    static double cross(Vec2 a,Vec2 b){return a.x*b.y-a.y*b.x;}
    void cut(Vec2 a,Vec2 b) {
        if(polygon_.empty())return;
        const auto edge=b-a;
        // Most planes do not cross the quad; avoid copying for those planes.
        bool inside=false,outside=false;
        for(auto p:polygon_) {if(cross(edge,p-a)>=0)inside=true;else outside=true;}
        if(!outside)return;
        if(!inside){polygon_.clear();return;}
        scratch_.clear();
        auto previous=polygon_.back();double before=cross(edge,previous-a);
        for(auto p:polygon_) {
            double after=cross(edge,p-a);
            if((after>=0)!=(before>=0))scratch_.push_back(previous+(p-previous)*(before/(before-after)));
            if(after>=0)scratch_.push_back(p);
            previous=p;before=after;
        }
        polygon_.swap(scratch_);
    }
public:
    RouteClipper(){polygon_.reserve(8);scratch_.reserve(8);}
    const std::vector<Vec2>& clip(const std::array<Vec2,4>& quad,const MapProjection& projection,double top) {
        polygon_.clear();
        // Transform once per quad and reject using its entire ribbon bounds,
        // including its width. Endpoints outside the viewport can still cross it.
        double l=INFINITY,r=-INFINITY,b=INFINITY,t=-INFINITY;
        const double c=std::cos(projection.angle),s=std::sin(projection.angle);
        for(auto p:quad) {
            p=p-projection.center;
            p={projection.anchor.x+projection.scale*(p.x*c-p.y*s),
               projection.anchor.y+projection.scale*(p.x*s+p.y*c)};
            polygon_.push_back(p);
            l=std::min(l,p.x);r=std::max(r,p.x);b=std::min(b,p.y);t=std::max(t,p.y);
        }
        const double left=(600-projection.width)*.5,right=600-left;
        const double bottom=projection.bottom;
        if(r<left||l>right||t<bottom||b>top||bottom>=top) {polygon_.clear();return polygon_;}
        cut({left,bottom},{right,bottom});cut({right,top},{left,top});
        cut({left,top},{left,bottom});cut({right,bottom},{right,top});
        return polygon_;
    }
};
}
