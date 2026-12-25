#include "lua_vertex_buffer.hpp"
extern "C" {
#include "lualib.h"
}
#include <iostream>
#include "test_support.hpp"

int main() {
    lua_State* L=luaL_newstate();if(!L)return 1;
    try {
        oans::LuaVertexBuffer buffer;buffer.bind(L);
        luaL_requiref(L,"_G",luaopen_base,1);lua_pop(L,1);
        auto run=[&](const char* script,bool success=true) {
            lua_settop(L,0);const bool ok=luaL_dostring(L,script)==LUA_OK;
            if(ok!=success)throw std::runtime_error(ok?"Expected Lua batch rejection":lua_tostring(L,-1));
        };
        auto copy=[&](int n) {lua_settop(L,0);lua_pushinteger(L,n);std::vector<oans::A350Vertex> out;buffer.copy(L,out);return out;};
        scenario("lua/nonfinite-payload");
        run("native_draw_reset(); native_draw_tri(1,2,3,4,5,0/0,0,0,0)",false);copy(0);
        scenario("lua/map-clipping-and-budget");
        run("native_map_triangle(0,0,10,0,0,0/0,1,0,0,0,6)",false);copy(0);
        run("local c,n=native_map_triangle(-10,10,10,10,10,30,1,0,0,0,3); assert(c==12 and n==3)");
        auto clipped=copy(3);
        verify(clipped[0].x==0&&clipped[0].y==560&&clipped[1].x==0&&clipped[1].y==580,
               "clipped fan preserves winding and projects into panel pixels");
        run("native_draw_reset(); local c,n=native_map_line(-20,5,-5,5,1,1,0,0,0,18); assert(c==0 and n==0)");
        run("local c,n=native_map_line(1,1,1,1,1,1,0,0,0,18); assert(c==8 and n==0)");
        run("local c,n=native_map_line(0,0,1,1,1,1,0,0,0,17); assert(c==8 and n==0)");copy(0);
        run("local c,n=native_map_line(-20,5,-5,5,0xff123456,1,10,0,0,18); assert(c==8 and n==18)");
        auto line=copy(18);
        verify(line[0].x==-21&&line[0].y==591&&line[0].rgba==0xff123456&&line[8].rgba==0x123456,
               "map margin, square caps and transparent AA");
        run("native_draw_reset()");
        scenario("lua/capacity-count-reset");
        run("for i=1,60000 do native_draw_tri(1,2,3,4,5,6,0,0,0) end");copy(180000);
        run("native_draw_tri(1,2,3,4,5,6,0,0,0)",false);copy(180000);
        bool rejected=false;try{copy(179997);}catch(const std::runtime_error&){rejected=true;}
        if(!rejected)throw std::runtime_error("Mismatched Lua/native count accepted");
        run("native_draw_reset()");copy(0);
        run("native_draw_tri(1,2,3,4,5,6,0,0,0)");copy(3);
        buffer.detail_quality(1);
        run("native_draw_reset(); for i=1,90000 do native_draw_tri(1,2,3,4,5,6,0,0,0) end");copy(270000);
        run("native_draw_tri(1,2,3,4,5,6,0,0,0)",false);
        buffer.detail_quality(0);
        run("for i=1,100000 do native_draw_tri(1,2,3,4,5,6,0,0,0) end");copy(570000);
        buffer.detail_quality(4);
        run("native_draw_reset(); for i=1,60000 do native_draw_tri(1,2,3,4,5,6,0,0,0) end");copy(180000);
        run("native_draw_tri(1,2,3,4,5,6,0,0,0)",false);
        luaL_openlibs(L);
        if(luaL_dofile(L,"assets/a350/map_engine.lua")!=LUA_OK||
           luaL_dofile(L,"tests/pavement_detail_tests.lua")!=LUA_OK)
            throw std::runtime_error(lua_tostring(L,-1));
        lua_close(L);std::cout<<"PASS native vertex batches: topology, UV, ABGR, AA, malformed/nonfinite payload, capacity, reset and count validation\n";
        return 0;
    }catch(const std::exception& e){std::cerr<<e.what()<<'\n';lua_close(L);return 1;}
}
