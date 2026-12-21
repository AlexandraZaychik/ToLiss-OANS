#pragma once

#include "efis_attachments.hpp"
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <string_view>

namespace oans::efis_zoom {

enum class Installation { stock, cockpit_only, full };

struct Profile {
    Installation installation=Installation::stock;
    bool a339=false;
    bool a330_geometry=false;
    double cg_z_ft=0;

    bool installed() const { return installation!=Installation::stock; }
    bool projected_wheel() const { return installation==Installation::full; }
};

namespace detail {
inline bool has_pair(const std::filesystem::path& path,std::string_view directive,bool* cockpit_only=nullptr) {
    std::ifstream cockpit(path,std::ios::binary);
    std::string line;
    int found=0;
    while(std::getline(cockpit,line)) {
        if(cockpit_only && line.find("# OANS EFIS cockpit-only ")==0)*cockpit_only=true;
        if(line.find("calibra/efis/range_")==std::string::npos)continue;
        std::istringstream row(line);
        std::string op,ref;
        if(!(row>>op)||op!=directive)continue;
        if(op=="ATTR_manip_drag_axis") {
            std::string cursor;
            double x,y,z,low,high;
            if(!(row>>cursor>>x>>y>>z>>low>>high>>ref)||low!=-5||high!=5)continue;
        } else {
            double x,y,z;
            if(!(row>>x>>y)||(op=="ANIM_rotate_begin"&&!(row>>z))||!(row>>ref))continue;
        }
        if(ref=="calibra/efis/range_capt")found|=1;
        if(ref=="calibra/efis/range_fo")found|=2;
        if(found==3)return true;
    }
    return false;
}
} // namespace detail

inline Profile inspect(const std::filesystem::path& root,std::string_view backend,std::string_view icao,
                       const std::filesystem::path& acf={}) {
    Profile profile;
    const bool a320=icao=="A320" || icao=="A20N";
    const char* cockpit="cockpit_INN.obj";
    if(backend=="toliss") {
        if(icao=="A339") {
            profile.a339=true;
            cockpit="A330-900_cockpit_INN.obj";
        } else if(icao=="A346") {
            cockpit="A340-600_cockpit_INN.obj";
        } else if(!a320 && icao!="A321" && icao!="A21N")return profile;
    } else if((backend=="lr" && icao=="A333") || (backend=="calibra" && icao=="A332")) {
        profile.a330_geometry=true;
        profile.cg_z_ft=icao=="A332"?89.284:97.0;
        cockpit="objects/cockpit/A330_cockpit.obj";
    } else return profile;

    auto attachments=acf.empty()?Attachments{}:read_attachments(acf);
    auto object=[&](const std::filesystem::path& conventional) {
        auto rel=attachments.find(lower_ascii(conventional.filename().string()));
        return root/(rel.empty()?conventional:rel);
    };
    bool cockpit_only=false;
    if(!detail::has_pair(object(cockpit),"ATTR_manip_drag_axis",&cockpit_only))return profile;
    // Only the explicitly marked single-file patch can skip A320 visual checks.
    if(cockpit_only) {
        profile.installation=Installation::cockpit_only;
        return profile;
    }
    if(a320 && (!detail::has_pair(object("objects/knobs.obj"),"ANIM_rotate_begin") ||
                !detail::has_pair(object("objects/lamps.obj"),"ANIM_hide")))return profile;
    profile.installation=Installation::full;
    return profile;
}

} // namespace oans::efis_zoom
