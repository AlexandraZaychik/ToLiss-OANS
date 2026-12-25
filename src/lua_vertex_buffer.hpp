#pragma once
#include "a350_map.hpp"
extern "C" {
#include "lua.h"
#include "lauxlib.h"
}
#include <cmath>
#include <algorithm>
#include <limits>
#include <stdexcept>

namespace oans {
// Preserve the upstream triangle order, writing directly to a contiguous buffer.
class LuaVertexBuffer {
    size_t limit_=180000;
    std::vector<A350Vertex> data_;
    static LuaVertexBuffer& target(lua_State* L,int args,size_t count) {
        auto& self=*static_cast<LuaVertexBuffer*>(lua_touserdata(L,lua_upvalueindex(1)));
        luaL_argcheck(L,lua_gettop(L)==args,1,"invalid vertex batch arguments");
        luaL_argcheck(L,count==0||(count<=self.limit_&&self.data_.size()<=self.limit_-count),1,"vertex buffer capacity exceeded");
        // Ultra has no fixed geometry cap. Grow before emitting a complete batch;
        // report allocation failure through Lua without unwinding across pcall.
        bool allocated=true;
        if(self.data_.size()+count>self.data_.capacity()) {
            try {self.data_.reserve(std::max(self.data_.size()+count,
                std::min(self.limit_,self.data_.capacity()*2)));}
            catch(const std::exception&) {allocated=false;}
        }
        if(!allocated)luaL_error(L,"vertex buffer allocation failed");
        return self;
    }
    static float scalar(lua_State* L,int i) {
        const float value=static_cast<float>(luaL_checknumber(L,i));
        luaL_argcheck(L,std::isfinite(value),i,"nonfinite draw vertex");
        return value;
    }
    static std::uint32_t colour(lua_State* L,int i) {
        const auto value=luaL_checkinteger(L,i);
        luaL_argcheck(L,value>=0&&static_cast<lua_Unsigned>(value)<=0xffffffffu,i,"invalid packed colour");
        return static_cast<std::uint32_t>(value);
    }
    void vertex(float x,float y,float u,float v,std::uint32_t c){data_.push_back({x,y,u,v,c});}
    static int reset(lua_State* L) {target(L,0,0).data_.clear();return 0;}
    static int triangle(lua_State* L) {
        auto& self=target(L,9,3);
        float xy[6];for(int i=0;i<6;++i)xy[i]=scalar(L,i+1);
        const auto c=colour(L,7);const float u=scalar(L,8),v=scalar(L,9);
        for(int i=0;i<6;i+=2)self.vertex(xy[i],xy[i+1],u,v,c);
        return 0;
    }
    static int quad(lua_State* L) {
        auto& self=target(L,9,6);
        float a[8];for(int i=0;i<8;++i)a[i]=scalar(L,i+1);
        const auto c=colour(L,9);
        const float xy[]={a[0],a[1],a[2],a[1],a[2],a[3],a[0],a[1],a[2],a[3],a[0],a[3]};
        const float uv[]={a[4],a[5],a[6],a[5],a[6],a[7],a[4],a[5],a[6],a[7],a[4],a[7]};
        for(int i=0;i<12;i+=2)self.vertex(xy[i],xy[i+1],uv[i],uv[i+1],c);
        return 0;
    }
    static int quad4(lua_State* L) {
        auto& self=target(L,13,6);
        float a[12];for(int i=0;i<12;++i)a[i]=scalar(L,i+1);
        const auto c=colour(L,13);
        const int corners[]={0,2,4,0,4,6};
        const float uv[]={a[8],a[9],a[10],a[9],a[10],a[11],a[8],a[9],a[10],a[11],a[8],a[11]};
        for(int i=0;i<6;++i)self.vertex(a[corners[i]],a[corners[i]+1],uv[2*i],uv[2*i+1],c);
        return 0;
    }
    void emit_line(const float* xy,std::uint32_t c,std::uint32_t transparent,float u,float v) {
        // p1,p2,p3,p4,q1,q2,r1,r2, with the exact upstream AA edge colours.
        const int corners[]={0,1,2,0,2,3,0,1,5,0,5,4,3,2,7,3,7,6};
        for(int i=0;i<18;++i) {
            const int k=corners[i];vertex(xy[2*k],xy[2*k+1],u,v,k<4?c:transparent);
        }
    }
    static int line(lua_State* L) {
        auto& self=target(L,20,18);
        float xy[16];for(int i=0;i<16;++i)xy[i]=scalar(L,i+1);
        self.emit_line(xy,colour(L,17),colour(L,18),scalar(L,19),scalar(L,20));
        return 0;
    }
    // Fixed ND projection (2*x,600-2*y). Keep doubles through clipping and
    // AA expansion. Lua tracks estimated drawing cost separately from vertices.
    static double coordinate(lua_State* L,int i) {
        double x=luaL_checknumber(L,i);
        luaL_argcheck(L,std::abs(x)<=std::numeric_limits<float>::max()/32,i,"invalid map coordinate");
        return x;
    }
    static int counts(lua_State* L,int cost,int vertices) {
        lua_pushinteger(L,cost);lua_pushinteger(L,vertices);return 2;
    }
    static int map_line(lua_State* L) {
        double x=coordinate(L,1),y=coordinate(L,2);
        double dx=coordinate(L,3)-x,dy=coordinate(L,4)-y;
        const auto c=colour(L,5);
        const double hw=std::max(.5,coordinate(L,6)),pad=coordinate(L,7);
        const float u=scalar(L,8),v=scalar(L,9);
        double lo=0,hi=1;
        auto clip=[&](double p,double q) {
            if(p==0)return q>=0;
            if(p<0)lo=std::max(lo,q/p);else hi=std::min(hi,q/p);
            return lo<=hi;
        };
        if(!clip(-dx,x+pad)||!clip(dx,300+pad-x)||!clip(-dy,y+pad)||!clip(dy,300+pad-y))
            return counts(L,0,0);
        double ax=2*(x+lo*dx),ay=600-2*(y+lo*dy),bx=2*(x+hi*dx),by=600-2*(y+hi*dy);
        dx=bx-ax;dy=by-ay;
        const double len=std::sqrt(dx*dx+dy*dy);
        if(len<1e-9||luaL_checknumber(L,10)<18)return counts(L,8,0);
        auto& self=target(L,10,18);
        const double ux=dx/len,uy=dy/len;
        ax-=ux*hw;ay-=uy*hw;bx+=ux*hw;by+=uy*hw;
        const double ix=-uy*hw,iy=ux*hw,ox=-uy*(hw+1),oy=ux*(hw+1);
        const double points[]={ax+ix,ay+iy,bx+ix,by+iy,bx-ix,by-iy,ax-ix,ay-iy,
                               ax+ox,ay+oy,bx+ox,by+oy,ax-ox,ay-oy,bx-ox,by-oy};
        float xy[16];for(int i=0;i<16;++i)xy[i]=static_cast<float>(points[i]);
        self.emit_line(xy,c,c&0xffffff,u,v);
        return counts(L,8,18);
    }
    static int map_triangle(lua_State* L) {
        struct Point {double x,y;};
        // A convex triangle gains at most one point per clipping plane.
        Point a[7],b[7];
        const double low=-coordinate(L,8),high=300-low;
        luaL_argcheck(L,low<=0,8,"negative padding");
        bool inside=true;
        for(int i=0;i<3;++i) {
            a[i]={coordinate(L,2*i+1),coordinate(L,2*i+2)};
            const auto p=a[i];
            inside=inside&&p.x>=low&&p.x<=high&&p.y>=low&&p.y<=high;
        }
        int n=3;
        Point *src=a,*dst=b;
        // Same four Sutherland-Hodgman passes as dl_poly, without Lua tables.
        for(int k=0;!inside&&k<4;++k) {
            const double edge=k%2?high:low;
            auto component=[k](Point p){return k<2?p.x:p.y;};
            auto kept=[&](double d){return k%2?d<=edge:d>=edge;};
            Point prev=src[n-1];int m=0;
            for(int j=0;j<n;++j) {
                Point cur=src[j];
                double p=component(prev),q=component(cur);
                if(kept(p)!=kept(q)) {
                    const double t=(edge-p)/(q-p);
                    if(m>=7)return luaL_error(L,"invalid clipped triangle");
                    dst[m++]={prev.x+(cur.x-prev.x)*t,prev.y+(cur.y-prev.y)*t};
                }
                if(kept(q)) {
                    if(m>=7)return luaL_error(L,"invalid clipped triangle");
                    dst[m++]=cur;
                }
                prev=cur;
            }
            if(m<3)return counts(L,0,0);
            n=m;std::swap(src,dst);
        }
        const auto c=colour(L,7);
        const float u=scalar(L,9),v=scalar(L,10);
        const double room=luaL_checknumber(L,11);
        int count=0;
        while(count+3<=room&&count<3*(n-2))count+=3;
        auto& self=target(L,11,count);
        for(int i=0;i<count/3;++i)for(int j:{0,i+1,i+2})
            self.vertex(float(src[j].x*2),float(600-src[j].y*2),u,v,c);
        return counts(L,6*(n-2),count);
    }
public:
    LuaVertexBuffer(){data_.reserve(limit_);}
    void detail_quality(int quality) {
        limit_=quality==0?std::numeric_limits<size_t>::max():quality==1?270000:180000;
        if(quality==1)data_.reserve(limit_);
    }
    void bind(lua_State* L) {
        const std::pair<const char*,lua_CFunction> functions[]={
            {"native_draw_reset",reset},{"native_draw_tri",triangle},{"native_draw_quad",quad},
            {"native_draw_quad4",quad4},{"native_draw_line",line},
            {"native_map_line",map_line},{"native_map_triangle",map_triangle}};
        for(const auto& f:functions){lua_pushlightuserdata(L,this);lua_pushcclosure(L,f.second,1);lua_setglobal(L,f.first);}
    }
    void copy(lua_State* L,std::vector<A350Vertex>& out) const {
        int valid=0;const auto count=lua_tointegerx(L,1,&valid);
        if(!valid||count<0||count%3||static_cast<lua_Unsigned>(count)!=data_.size())
            throw std::runtime_error("A350 invalid triangle buffer");
        out.assign(data_.begin(),data_.end());
    }
};
}
