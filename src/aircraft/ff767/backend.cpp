#include "backend.hpp"
#include "aircraft_profile.hpp"
#include <XPLMDataAccess.h>
#include <XPLMPlanes.h>
#include <array>
#include <string_view>

namespace oans::ff767 {
namespace {
using aircraft::DataAccess;
using path = std::filesystem::path;
using Screen = std::array<std::string_view, 14>;

std::string identify(const path& model) {
    auto name = model.stem().u8string();
    std::transform(name.begin(), name.end(), name.begin(),
        [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    const std::pair<const char*, const char*> types[] = {
        {"767-200er", "B762"}, {"767-300er", "B763"}, {"767-400er", "B764"},
        {"767-f", "B763"}, {"767-sf", "B762"}
    };
    const char* icao = nullptr;
    for (const auto& type : types) {
        if (name == std::string(type.first) + "_xp12") {
            name = type.first;
            icao = type.second;
            break;
        }
    }
    if (!icao) return {};
    std::ifstream file(model);
    std::string line;
    bool author = false, type = false;
    while (std::getline(file, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line == "P acf/_author FlightFactor and StepToSky") author = true;
        if (line == std::string("P acf/_ICAO ") + icao) type = true;
        if (author && type) return name;
    }
    return {};
}

bool matches() {
    char name[512]{}, filename[2048]{};
    XPLMGetNthAircraftModel(0, name, filename);
    const auto model = std::filesystem::u8path(filename);
    std::error_code error;
    const auto modified = std::filesystem::last_write_time(model, error);
    if (error) return false;
    static path cached;
    static std::filesystem::file_time_type stamp;
    static bool result = false;
    if (model != cached || modified != stamp) {
        result = !identify(model).empty();
        cached = model;
        stamp = modified;
    }
    return result;
}

profile::AircraftProfile fpds_profile;
bool has_fpds = false;
bool load_profile(const path& directory, const path& model, const std::string&, path& loaded, std::string& error) {
    loaded.clear();
    has_fpds = false;
    const auto id = identify(model);
    if (id.empty()) {
        profile::current = {};
        error = "Unsupported FlightFactor 767 aircraft identity";
        return false;
    }
    const auto base = directory / (id + ".json");
    if (!profile::load_file(base, error)) return false;
    const auto classic = profile::current;
    if (id != "767-400er") {
        if (!profile::load_file(directory / (id + "-fpds.json"), error)) return false;
        fpds_profile = profile::current;
        profile::current = classic;
        has_fpds = true;
    }
    loaded = base;
    return true;
}

bool fpds(const DataAccess& d) { return has_fpds && d.value("ff_fpds", 0, 0) != 0; }

const profile::AircraftProfile& layout(const DataAccess& d) {
    return fpds(d) ? fpds_profile : profile::current;
}

bool ready(const DataAccess& d) {
    return d.numeric("ff_nd_type", 0) && (!has_fpds || d.numeric("ff_fpds", 0));
}

bool powered(const DataAccess& d) {
    for (int i = 0; i < 4; ++i)
        if (d.value("ff_bus", i, 0) > 10) return true;
    return d.value("ff_avionics", 0, 0) != 0;
}

bool position(const DataAccess& d, int side) {
    if (side < 0) return position(d, 0) || position(d, 1);
    return powered(d) && d.value(side ? "ff_heading_flag1" : "ff_heading_flag0", 0, 0) == 0;
}

int mode(const DataAccess& d, int side) {
    const char* key = !has_fpds ? (side ? "ff_mode_7641" : "ff_mode_7640") :
        fpds(d) ? (side ? "ff_mode_fpds1" : "ff_mode_fpds0") : (side ? "ff_mode1" : "ff_mode0");
    return d.value(key, 0, -1) == 3 ? 4 : 3;
}

const char* blocked(const DataAccess& d, int side, bool test, bool) {
    if (!ready(d)) return "FLIGHTFACTOR 767 DISPLAY INTERFACE UNAVAILABLE";
    if (test) return "";
    if (!position(d, side)) return "FLIGHTFACTOR 767 DISPLAY OFF OR HEADING INVALID";
    return "";
}

const double* uv(const DataAccess& d, int side, bool pfd) {
    const auto& p = layout(d);
    return pfd ? p.pfd_uv[0][side] : p.nd_uv[0][side];
}

const double (*corners(const DataAccess& d, int side))[3] {
    return layout(d).nd_corners[side];
}

std::string_view trim(std::string_view v) {
    const auto first = v.find_first_not_of(' ');
    if (first == v.npos) return {};
    return v.substr(first, v.find_last_not_of(' ') - first + 1);
}

bool airport(std::string_view v) {
    return v.size() == 4 && std::all_of(v.begin(), v.end(), [](char c) { return c >= 'A' && c <= 'Z'; });
}

bool runway(std::string_view v) {
    if (v.size() < 2 || v.size() > 3 || v[0] < '0' || v[0] > '3' || v[1] < '0' || v[1] > '9')
        return false;
    const int number = (v[0] - '0') * 10 + v[1] - '0';
    return number >= 1 && number <= 36 && (v.size() == 2 || std::string_view("LCR").find(v[2]) != v.npos);
}

std::string approach_runway(std::string_view value) {
    // Boeing arrival pages use approach IDs such as ILS01RZ, RNAV01R and VOR01.
    constexpr std::string_view prefixes[] = {"ILS", "LOC", "RNAV", "RNP", "VOR", "NDB", "GLS", "LDA", "SDF"};
    for (const auto prefix : prefixes) {
        if (value.substr(0, prefix.size()) != prefix) continue;
        auto number = value.substr(prefix.size());
        if (number.size() >= 3 && std::string_view("LCR").find(number[2]) != number.npos)
            number = number.substr(0, 3);
        else number = number.substr(0, 2);
        if (runway(number)) return std::string(number);
    }
    return {};
}

class CduFms final : public FmsSource {
    struct Display { XPLMDataRef lines{}, width{}, symbols{}; };
    std::array<Display, 2> displays_{};
    FmsPlan plan_;
    unsigned generation_ = 0;
    double next_ = 0;
    std::string arrival_airport_, arrival_runway_;
    std::string status_ = "WAITING FOR ACTIVE ROUTE CDU PAGE";

    void read_route(const Screen& rows) {
        if (rows[0].find("ACT   RTE ") == rows[0].npos ||
            trim(rows[1].substr(0, 12)) != "ORIGIN" || trim(rows[1].substr(12)) != "DEST") return;
        const auto from = trim(rows[2].substr(0, 12)), to = trim(rows[2].substr(12));
        if (!airport(from) || !airport(to)) return;
        if (plan_.observed && (plan_.origin.airport != from || plan_.destination.airport != to)) {
            arrival_airport_.clear();
            arrival_runway_.clear();
        }
        const auto dep = trim(rows[4].substr(0, 8));
        plan_.origin = {std::string(from), runway(dep) ? std::string(dep) : std::string{}};
        plan_.destination.airport = to;
        plan_.observed = true;
        plan_.reason = "FF767 ACTIVE CDU ROUTE";
    }

    void read_arrival(const Screen& rows) {
        const auto header = trim(rows[0]);
        if (header.size() < 13 || header.substr(4, 9) != " ARRIVALS" || !airport(header.substr(0, 4)))
            return;
        for (const auto row : rows) {
            const auto marker = row.find("<ACT>", 11);
            if (marker == row.npos) continue;
            auto value = approach_runway(trim(row.substr(marker + 5)));
            if (value.empty()) continue;
            arrival_airport_ = header.substr(0, 4);
            arrival_runway_ = std::move(value);
            return;
        }
    }

public:
    bool uses_mcdu_sampling_setting() const override { return false; }
    bool bind() override {
        for (int side = 0; side < 2; ++side) {
            const std::string prefix = side ? "1-sim/cduR/display/" : "1-sim/cduL/display/";
            displays_[side] = {XPLMFindDataRef((prefix + "numOfLines").c_str()),
                               XPLMFindDataRef((prefix + "numOfSymbolsInLine").c_str()),
                               XPLMFindDataRef((prefix + "symbols").c_str())};
        }
        return ready();
    }
    void bind_activity() override {}
    bool ready() const override {
        for (const auto& d : displays_) if (d.lines && d.width && d.symbols) return true;
        return false;
    }
    void tick(double now, bool usable) override {
        if (!usable || now < next_) return;
        next_ = now + .4;
        const auto previous = plan_;
        for (const auto& d : displays_) {
            if (!d.lines || !d.width || !d.symbols || XPLMGetDatai(d.lines) != 14 || XPLMGetDatai(d.width) != 24)
                continue;
            std::array<char, 336> data{};
            if (XPLMGetDatab(d.symbols, data.data(), 0, static_cast<int>(data.size())) != static_cast<int>(data.size()))
                continue;
            for (char& c : data) if (c == '\0') c = ' ';
            Screen rows;
            for (std::size_t i = 0; i < rows.size(); ++i) rows[i] = std::string_view(data.data() + i * 24, 24);
            read_route(rows);
            read_arrival(rows);
        }
        if (!plan_.observed) return;
        plan_.destination.runway = arrival_airport_ == plan_.destination.airport ? arrival_runway_ : "";
        status_ = plan_.destination.runway.empty() ? "OPEN ACTIVE ARRIVALS PAGE FOR LANDING RUNWAY" : "FF767 ACTIVE ROUTE";
        if (previous.origin.airport != plan_.origin.airport || previous.origin.runway != plan_.origin.runway ||
            previous.destination.airport != plan_.destination.airport || previous.destination.runway != plan_.destination.runway) {
            ++generation_;
            if (log_event) log_event("FF767 CDU route " + plan_.origin.airport + " " + plan_.origin.runway +
                                     " -> " + plan_.destination.airport + " " + plan_.destination.runway);
        }
    }
    void reset_tracking() override {
        if (plan_.observed) ++generation_;
        plan_ = {};
        next_ = 0;
        arrival_airport_.clear();
        arrival_runway_.clear();
        status_ = "WAITING FOR ACTIVE ROUTE CDU PAGE";
    }
    void clear(bool) override { reset_tracking(); displays_ = {}; }
    const FmsPlan& plan() const override { return plan_; }
    const std::string& status() const override { return status_; }
    unsigned generation() const override { return generation_; }
    void diagnostics(std::ostream& out, double, bool enabled) const override {
        out << "FMS source=FF767_CDU enabled=" << enabled << " bound=" << ready()
            << " origin=" << plan_.origin.airport << ' ' << plan_.origin.runway
            << " destination=" << plan_.destination.airport << ' ' << plan_.destination.runway
            << " status=" << status_ << '\n';
    }
};

std::unique_ptr<FmsSource> make_fms() { return std::make_unique<CduFms>(); }
void diagnostics(std::ostream& out, const DataAccess& d) {
    out << "FF767 display_ready=" << ready(d) << " fpds=" << fpds(d) << " powered=" << powered(d)
        << " captain_mode=" << mode(d, 0) << " fo_mode=" << mode(d, 1) << '\n';
}
}

aircraft::NdRangeSelector range_selector(int side) {
    if(has_fpds)return {side?"ff_range1":"ff_range0",5};
    return {side?"ff_range_7641":"ff_range_7640",6};
}

bool minimum_nd_range(const aircraft::DataAccess& d,int side) {
    const char* key=range_selector(side).key;
    return d.numeric(key,0)&&d.value(key,0,-1)==0;
}

const aircraft::Backend& backend() {
    static const aircraft::Backend value{
        "ff767", "FlightFactor", {
            {"ff_nd_type", "757Avionics/ND/type"}, {"ff_fpds", "1-sim/ngpanel"},
            {"ff_mode0", "1-sim/ndpanel/1/hsiModeRotary"}, {"ff_mode1", "1-sim/ndpanel/2/hsiModeRotary"},
            {"ff_mode_fpds0", "1-sim/efis/ctrlPanel/1/hsiModeRotary"}, {"ff_mode_fpds1", "1-sim/efis/ctrlPanel/2/hsiModeRotary"},
            {"ff_mode_7640", "1-sim/ckpt/cptHsiModeSwitch/anim"}, {"ff_mode_7641", "1-sim/ckpt/foHsiModeSwitch/anim"},
            {"ff_range0", "1-sim/ndpanel/1/hsiRangeRotary"}, {"ff_range1", "1-sim/ndpanel/2/hsiRangeRotary"},
            {"ff_range_7640", "1-sim/ckpt/cptHsiRangeSwitch/anim"}, {"ff_range_7641", "1-sim/ckpt/foHsiRangeSwitch/anim"},
            {"ff_heading_flag0", "757Avionics/irs/mag_hdg_cpt_flag"}, {"ff_heading_flag1", "757Avionics/irs/mag_hdg_fo_flag"},
            {"ff_bus", "sim/cockpit2/electrical/bus_volts"}, {"ff_avionics", "sim/cockpit/electrical/avionics_on"}
        }, matches, ready, diagnostics, load_profile, make_fms, mode, position, powered, blocked,
        [](const DataAccess&, int, bool) { return false; }, uv,
        [](const DataAccess&, int, bool) { return 1.0; }, corners,false,range_selector
    };
    return value;
}
}
