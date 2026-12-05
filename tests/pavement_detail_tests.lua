-- Exercise the generated surface renderer with deterministic geometry.
local function upvalue(fn, wanted)
    for i = 1, 100 do
        local name, value = debug.getupvalue(fn, i)
        if not name then break end
        if name == wanted then return value end
    end
    error('missing renderer upvalue: ' .. wanted)
end

-- The outline visits (0, 60) twice to close a retraced spur. A distance-only
-- pass drops the second visit, leaving a diagonal that fills outside the square.
local ring = {}
local meters_to_degrees = 180 / (math.pi * 6371000)
for _, point in ipairs({{0,0}, {60,0}, {60,60}, {0,60}, {-40,60}, {-5,60}, {0,60}}) do
    ring[#ring + 1] = {lat=point[2] * meters_to_degrees, lon=point[1] * meters_to_degrees}
end
local square = {icao='TEST', rwys={}, ends={}, polys={{rings={ring}}}, lines={}, nets={}, stands={}}
upvalue(a350_load, 'build_geo')(square)
local function covered(chunks, x, y)
    local function side(ax, ay, bx, by)
        return (bx - ax) * (y - ay) - (by - ay) * (x - ax)
    end
    for _, chunk in ipairs(chunks) do
        for i = 1, #chunk.t, 6 do
            local ax, ay, bx, by, cx, cy = table.unpack(chunk.t, i, i + 5)
            local a, b, c = side(ax, ay, bx, by), side(bx, by, cx, cy), side(cx, cy, ax, ay)
            if math.abs(a + b + c) > 1e-8 and
                ((a >= 0 and b >= 0 and c >= 0) or (a <= 0 and b <= 0 and c <= 0)) then return true end
        end
    end
    return false
end
for _, level in ipairs({'fill_m', 'fill_c', 'fill'}) do
    local fill = square.geo.polys[1][level]
    assert(covered(fill, 29, 32), level .. ' must fill inside the pavement')
    assert(not covered(fill, -2, 35), level .. ' must preserve the junction and stay inside the pavement')
end
print('PASS pavement junction preserved by all three geometry levels')

local map = upvalue(a350_render, 'MAPX')
local dl = upvalue(a350_render, 'DL')
local function rectangle(x0, y0, x1, y1)
    local nodes = {}
    for _, point in ipairs({{x0,y0}, {x1,y0}, {x1,y1}, {x0,y1}}) do
        nodes[#nodes + 1] = {lat=point[2] * meters_to_degrees, lon=point[1] * meters_to_degrees}
    end
    return nodes
end

-- The K3/K4 arrangement has an independent pavement inside another polygon's hole.
local strip = {rings={rectangle(10,35,70,65)}}
local surround = {rings={rectangle(0,0,120,120), rectangle(30,25,95,95)}}
local samples = {{50,50,true}, {80,70,false}, {15,75,true}}
dl.rectf = function() end
for _, polys in ipairs({{strip,surround}, {surround,strip}}) do
    local apt = {icao='TEST', rwys={}, ends={}, polys=polys, lines={}, nets={}, stands={}}
    upvalue(a350_load, 'build_geo')(apt)
    for _, quality in ipairs({0,3,5}) do
        local result = {}
        dl.tri = function(ax, ay, bx, by, cx, cy, colour)
            local triangle = {t={ax,ay,bx,by,cx,cy}}
            for i, sample in ipairs(samples) do
                if covered({triangle}, sample[1], sample[2]) then result[i] = colour == 0xFF3E3E3E end
            end
        end
        local steps = map.surface_steps({G=apt.geo,XY=function(x,y) return x,y end,sc=1,
            x0=0,y0=0,cw=120,ch=120,vminx=0,vmaxx=120,vminy=0,vmaxy=120,
            rng=0.5,detail_quality=quality})
        assert(steps[1]()); assert(steps[2]())
        for i, sample in ipairs(samples) do
            assert((result[i] == true) == sample[3],
                ('incorrect pavement at (%d, %d), quality %d'):format(sample[1], sample[2], quality))
        end
    end
end
print('PASS independent pavement inside a hole survives either draw order at every geometry level')

local triangles, lines, width = 0, 0, nil
dl.rectf = function() dl.n = dl.n + 6 end
dl.tri = function() triangles = triangles + 1; dl.n = dl.n + 6 end
dl.line = function(_, _, _, _, _, th)
    lines = lines + 1; width = th; dl.n = dl.n + 8
end
local function chunks(n)
    local list = {}
    for i = 1, n do
        list[i] = {minx=0,miny=0,maxx=100,maxy=100,
            t={10,10,30,10,20,30},o={0,0,0,0,0,0}}
    end
    return list
end
local function edges(n)
    local list = {}
    for i = 1, n do
        list[i] = {minx=0,miny=0,maxx=100,maxy=100,xs={10,30},ys={10,30}}
    end
    return list
end
local polygon = {minx=0,miny=0,maxx=100,maxy=100,
    fill_c=chunks(1),fill_m=chunks(2),fill=chunks(3)}
local geometry = {has_pave=true,polys={polygon},pave_c=edges(1),pave_m=edges(2),pave=edges(3)}
local function draw(quality, range, scale)
    triangles, lines, width = 0, 0, nil
    local c = {G=geometry,XY=function(x,y) return x,y end,sc=scale or 0.5,
        x0=0,y0=0,cw=300,ch=300,vminx=0,vmaxx=100,vminy=0,vmaxy=100,
        detail_quality=quality,rng=range}
    local steps = map.surface_steps(c)
    assert(steps[1]()); assert(steps[2]()); assert(steps[4]())
    return triangles, lines, width, dl.n
end
local expected_levels = {
    {3,3,3,3}, -- ultra
    {3,3,3,3}, -- max
    {3,3,3,3}, -- xhigh
    {2,2,2,3}, -- high
    {1,1,2,3}, -- medium
    {1,1,1,1}, -- low
}
for quality = 0, 5 do
    for index, range in ipairs({2,1,0.2,0.1}) do
        local expected = expected_levels[quality+1][index]
        local t, l = draw(quality, range)
        assert(t == expected and l == expected, 'quality/range geometry mismatch')
    end
end
assert(select(1,draw(nil,0.2)) == 2, 'default must be medium')
assert(select(1,draw(nil,2)) == 1, 'default must use coarse geometry at 2 NM')
-- LOD is independent of display radius/scale. Width retains its old threshold.
for _, scale in ipairs({0.01,0.59,0.6,2}) do
    local t,l,w = draw(4,0.2,scale)
    assert(t == 2 and l == 2)
    assert(w == (scale >= 0.6 and 2 or 1), 'line width changed')
end
-- Stress chunks: fixed fine level, with progressively larger allowances.
polygon.fill = chunks(10000)
geometry.pave = edges(10000)
local xhigh_t,xhigh_l = draw(2,2)
local max_t,max_l = draw(1,2)
local ultra_t,ultra_l = draw(0,2)
assert(max_t == math.floor(xhigh_t * 1.5), 'max fill allowance is not +50%')
assert(max_l > xhigh_l and ultra_l == 10000, 'edge budget / ultra clipping')
assert(ultra_t == 10000, 'ultra fill was budget clipped')
print('PASS pavement quality: 24 range/quality combinations, default, scale independence, unchanged widths, +50% and unlimited budgets')
-- 787 range gates: runway/ILS holding lines at 2 NM and taxi holds at 1 NM.
local function holding_count(range, boeing)
    dl.n, lines = 0, 0
    local g={road={},wline={},dash_y={},tw_net={},tl={},tl_m={},
        hold=edges(1),ils_hold=edges(1),taxi_hold=edges(1)}
    local c={G=g,XY=function(x,y) return x,y end,sc=0.1,x0=0,y0=0,cw=300,ch=300,
        vminx=0,vmaxx=100,vminy=0,vmaxy=100,rng=range,boeing=boeing}
    local steps=map.surface_steps(c)
    assert(steps[7]())
    return lines
end
assert(holding_count(5,true)==0, '787 holding lines must be hidden at 5 NM')
assert(holding_count(2,true)==2, '787 runway and ILS holding lines must show at 2 NM')
assert(holding_count(1,true)==3 and holding_count(0.5,true)==3, '787 taxi holding line must show at 1 and 0.5 NM')
assert(holding_count(2,false)==0, 'other aircraft keep scale-based holding lines')
print('PASS 787 holding-line range gates')
local boeing_labels = upvalue(a350_render, 'boeing_labels')
dl.panel = true
local labels = {}
dl.text = function(_, _, _, name) labels[#labels+1]=name end
local function stand_labels(range)
    labels={}
    local c={rng=range,G={stand_lbls={{x=50,y=50,text='C4'}},lbl={}},vis={},
        x0=0,cw=300,map_bottom=300,vminx=0,vmaxx=100,vminy=0,vmaxy=100,
        XY=function(x,y) return x,y end,placed={},sc=0.1}
    boeing_labels(c)
    return #labels
end
assert(stand_labels(1)==0 and stand_labels(2)==0 and stand_labels(5)==0, '787 stands hidden above 0.5 NM')
assert(stand_labels(0.5)==1 and labels[1]=='C4', '787 stand label visible at 0.5 NM')
print('PASS 787 stand-label range gate')
