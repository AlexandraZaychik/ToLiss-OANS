// SPDX-License-Identifier: GPL-3.0-only
// Adapted from ToLissHUD nd.hpp for runway-only fallback.
#pragma once
#include <algorithm>
#include <regex>
#include <string>

namespace oans::toliss {
inline std::string parseNd(std::string text) {
    text.erase(std::remove_if(text.begin(),text.end(),[](char c){return c==' ' || c=='\r' || c=='\n';}),text.end());
    // Only correct O in the two mandatory numeric positions. Never repair
    // the approach type, parallel runway or procedure suffix by guessing.
    static const std::regex format("^(ILS|RNP|RNV|RNAV|VOR|VOR/DME|NDB|LOC)([O0-9]{2})([LCR]?)(?:-([A-Z]))?$");
    std::smatch m;
    if(!std::regex_match(text,m,format)) return {};
    std::string number=m[2];
    std::replace(number.begin(),number.end(),'O','0');
    if(number=="00" || number>"36") return {};
    return number+m[3].str();
}

inline std::string ndRunway(const std::string& left,const std::string& right) {
    auto a=parseNd(left),b=parseNd(right);
    if((!left.empty()&&a.empty())||(!right.empty()&&b.empty())||
       (!a.empty()&&!b.empty()&&a!=b))return {};
    return a.empty()?b:a;
}
}
