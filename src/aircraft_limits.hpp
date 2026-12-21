#pragma once
#include <string_view>

namespace oans::aircraft_limits {
// ICAO wingspan code for supported aircraft. Zero leaves unlisted types unrestricted.
inline constexpr char taxiway_class(std::string_view icao) {
    const auto family=icao.substr(0,3);
    if(icao=="A388"||icao=="B748"||icao=="B77X")return 'F';
    if(family=="A33"||family=="A34"||family=="A35"||family=="B78"||
       family=="B77"||icao=="B764"||icao=="B744")return 'E';
    if(family=="B76"||family=="B75")return 'D';
    if(family=="B73"||family=="B38"||family=="A32"||icao=="A318"||icao=="A319"||
       icao=="A19N"||icao=="A20N"||icao=="A21N"||icao=="FA8X"||icao=="FA7X")return 'C';
    return 0;
}

struct RunwayLimits {
    std::string_view icao;
    double minimum_length; // metres
    double minimum_width; // metres
};

// Airport eligibility: one runway must meet both limits.
// Unlisted aircraft have no additional runway size restriction.
inline constexpr RunwayLimits runway_limits[] = {
    {"A319", 1200, 30},
    {"A19N", 1200, 30},
    {"A320", 1200, 30},
    {"B738", 1200, 30}, // Zibo B738 uses the ToLiss A320 runway limits.
    {"A20N", 1200, 30},
    {"A321", 1200, 30},
    {"A21N", 1200, 30},
    {"A332", 1600, 45}, // Calibra A330-200 uses the same minimums as the A330-300.
    {"A333", 1600, 45},
    {"A339", 1600, 45},
    {"B762", 1200, 45},
    {"B763", 1200, 45},
    {"B764", 1200, 45},
    {"B788", 1600, 45},
    {"B789", 1600, 45},
    {"B78X", 1600, 45},
    {"A346", 1700, 45},
};

// The caller normalizes ICAO to uppercase.
inline constexpr RunwayLimits runway_limits_for(std::string_view icao) {
    for (const auto& limits : runway_limits)
        if (limits.icao == icao) return limits;
    return {icao, 0, 0};
}
}
