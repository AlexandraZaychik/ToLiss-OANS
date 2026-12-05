#include "backend.hpp"
#include <XPLMPlanes.h>
#include <XPLMUtilities.h>
#include <algorithm>
#include <array>
#include <fstream>
#include <optional>
#include <sstream>
#include <string_view>

namespace oans::falcon8x {
namespace {
namespace fs = std::filesystem;
using aircraft::DataAccess;
constexpr char dump_command[] = "aerobask/support_dump_fpl";
constexpr std::string_view dump_prefix = "[FALCON 8X INFO]: [LUA]: \"f8x_dump\"\t";
constexpr std::streamoff max_log_read = 256 * 1024;
constexpr double refresh_interval = 120;

bool matches() {
    char name[512]{}, filename[2048]{};
    XPLMGetNthAircraftModel(0, name, filename);
    const auto model = fs::u8path(filename);
    std::error_code error;
    const auto modified = fs::last_write_time(model, error);
    if (error) return false;
    static fs::path cached;
    static fs::file_time_type stamp;
    static bool result = false;
    if (model == cached && modified == stamp) return result;
    cached = model;
    stamp = modified;
    std::ifstream file(model);
    std::string line;
    bool studio = false, icao = false;
    while (std::getline(file, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        studio |= line == "P acf/_studio Aerobask";
        icao |= line == "P acf/_ICAO FA8X";
        if (studio && icao) break;
    }
    return result = studio && icao;
}

bool airport(std::string_view id) {
    return id.size() == 4 && id != "0000" && std::all_of(id.begin(), id.end(), [](char c) {
        return (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
    });
}

bool runway(std::string_view id) {
    if (id.size() < 2 || id.size() > 3 || id[0] < '0' || id[0] > '3' || id[1] < '0' || id[1] > '9')
        return false;
    const int number = (id[0] - '0') * 10 + id[1] - '0';
    return number >= 1 && number <= 36 && (id.size() == 2 || std::string_view("LCR").find(id[2]) != id.npos);
}

std::string approach_runway(const fs::path& root, const std::string& destination, const std::string& missed_approach_point) {
    if (destination.empty() || missed_approach_point.empty()) return {};
    const auto relative = fs::path("CIFP") / (destination + ".dat");
    std::ifstream file(root / "Custom Data" / relative);
    if (!file) file.open(root / "Resources" / "default data" / relative);
    std::string line, result;
    while (std::getline(file, line)) {
        if (line.compare(0, 6, "APPCH:") != 0) continue;
        std::istringstream record(line);
        std::array<std::string, 9> field;
        for (auto& value : field) std::getline(record, value, ',');
        // ARINC approach records carry the runway in the procedure ID and
        // mark the missed approach point in the fourth description character.
        const auto& code = field[2];
        const auto& description = field[8];
        if (field[4] != missed_approach_point || description.size() < 4 || description[3] != 'M') continue;
        if (code.size() < 3 || code.size() > 5 || code[0] < 'A' || code[0] > 'Z') return {};
        const bool has_side = code.size() > 3 && std::string_view("LCR").find(code[3]) != std::string_view::npos;
        const auto id = code.substr(1, has_side ? 3 : 2);
        if (!runway(id) || code.size() > id.size() + 2) return {};
        if (!result.empty() && result != id) return {};
        result = id;
    }
    return result;
}

struct Dump {
    FmsPlan plan;
    std::string missed_approach_point;
    bool active_header = false;
    unsigned legs = 0;
};

void read_header(Dump& dump, std::string_view text) {
    std::istringstream fields{std::string(text)};
    std::string state, route, label;
    if (!(fields >> state >> route) || state != "ACT") return;
    const auto slash = route.find('/');
    if (slash == std::string::npos) return;
    while (fields >> label && label != "legs") {}
    if (label != "legs" || !(fields >> dump.legs)) return;
    const auto origin = route.substr(0, slash), destination = route.substr(slash + 1);
    dump.active_header = true;
    if (airport(origin)) dump.plan.origin.airport = origin;
    if (airport(destination)) dump.plan.destination.airport = destination;
}

void read_leg(Dump& dump, std::string_view text) {
    std::istringstream fields{std::string(text)};
    unsigned index;
    std::string type, id, stage, flags;
    if (!(fields >> index >> type >> id >> stage >> flags)) return;
    const bool runway_fix = id.compare(0, 2, "RW") == 0 && runway(std::string_view(id).substr(2));
    if (stage == "DEP" && runway_fix && dump.plan.origin.runway.empty())
        dump.plan.origin.runway = id.substr(2);
    if (stage == "ARR") {
        if (runway_fix) dump.plan.destination.runway = id.substr(2);
        if (flags.find('M') != flags.npos) dump.missed_approach_point = id;
    }
}

class FalconFms final : public FmsSource {
    fs::path root_;
    XPLMCommandRef command_ = nullptr;
    std::streamoff offset_ = 0;
    bool read_positioned_ = false;
    bool refresh_pending_ = true;
    double poll_at_ = 0, request_at_ = 0, refresh_at_ = 0, deadline_ = 0;
    std::optional<Dump> dump_;
    FmsPlan plan_;
    unsigned generation_ = 0;

    void publish(FmsPlan next) {
        const bool changed = plan_.origin.airport != next.origin.airport || plan_.origin.runway != next.origin.runway ||
            plan_.destination.airport != next.destination.airport || plan_.destination.runway != next.destination.runway ||
            plan_.observed != next.observed || plan_.reason != next.reason;
        if (!changed) return;
        plan_ = std::move(next);
        ++generation_;
        if (log_event) log_event("FALCON 8X FMS " + plan_.reason + " origin=" + plan_.origin.airport +
            " departure_runway=" + plan_.origin.runway + " destination=" + plan_.destination.airport +
            " arrival_runway=" + plan_.destination.runway);
    }

    void read_line(std::string_view line) {
        constexpr std::string_view activate = "[FALCON 8X INFO]: [LUA]: \"fms\"\tfms.fpl_activate";
        if (line == activate) refresh_pending_ = true;
        if (deadline_ == 0 || line.substr(0, dump_prefix.size()) != dump_prefix) return;
        const auto entry = line.substr(dump_prefix.size());
        if (entry.find("[F8X] DUMP FPL ") == 0) dump_.emplace();
        if (!dump_) return;
        if (entry.find("[HDR] ") == 0) read_header(*dump_, entry.substr(6));
        if (entry.find("[LEG] ") == 0) read_leg(*dump_, entry.substr(6));
        if (entry.find("[END] ") != 0 || !dump_->active_header) return;
        std::istringstream end{std::string(entry.substr(6))};
        unsigned legs;
        std::string label;
        if (!(end >> legs >> label) || label != "legs" || legs != dump_->legs) return;

        auto next = std::move(dump_->plan);
        if (next.origin.airport.empty()) next.origin.runway.clear();
        if (next.destination.airport.empty()) next.destination.runway.clear();
        if (next.destination.runway.empty())
            next.destination.runway = approach_runway(root_, next.destination.airport, dump_->missed_approach_point);
        next.observed = !next.origin.airport.empty() || !next.destination.airport.empty();
        next.reason = next.observed ? "FALCON 8X ACTIVE FPL" : "FALCON 8X FLIGHT PLAN EMPTY";
        dump_.reset();
        deadline_ = 0;
        publish(std::move(next));
    }

    bool read_log() {
        std::ifstream file(root_ / "Log.txt", std::ios::binary | std::ios::ate);
        if (!file) return false;
        const std::streamoff end = file.tellg();
        if (end < 0) return false;
        if (!read_positioned_ || end < offset_ || end - offset_ > max_log_read) {
            read_positioned_ = true;
            offset_ = end;
            dump_.reset();
            deadline_ = 0;
            refresh_pending_ = true;
            return true;
        }
        file.seekg(offset_);
        std::string line;
        while (offset_ < end && std::getline(file, line) && !file.eof()) {
            offset_ += static_cast<std::streamoff>(line.size()) + 1;
            if (!line.empty() && line.back() == '\r') line.pop_back();
            read_line(line);
        }
        return true;
    }

public:
    bool uses_mcdu_sampling_setting() const override { return false; }
    bool bind() override {
        if (!command_) command_ = XPLMFindCommand(dump_command);
        if (root_.empty()) {
            char root[2048]{};
            XPLMGetSystemPath(root);
            if (root[0]) root_ = fs::u8path(root);
        }
        return ready();
    }
    void bind_activity() override {}
    bool ready() const override { return command_ && !root_.empty(); }
    void tick(double now, bool usable) override {
        if (!usable || !ready() || now < poll_at_) return;
        poll_at_ = now + 1;
        const bool readable = read_log();
        if (deadline_ && now >= deadline_) {
            dump_.reset();
            deadline_ = 0;
            FmsPlan unavailable;
            unavailable.reason = "FALCON 8X FPL DUMP UNAVAILABLE";
            publish(std::move(unavailable));
            refresh_at_ = now + 30;
        }
        if (!readable || deadline_ || now < request_at_ || (!refresh_pending_ && now < refresh_at_)) return;
        refresh_pending_ = false;
        // Refresh on plan activation, with a sparse fallback for changes that
        // do not emit an activation event. Take the file offset before issuing.
        deadline_ = now + 8;
        request_at_ = now + 3;
        refresh_at_ = now + refresh_interval;
        XPLMCommandOnce(command_);
    }
    void clear(bool) override {
        FalconFms fresh;
        fresh.log_event = log_event;
        *this = std::move(fresh);
    }
    void reset_tracking() override { clear(false); }
    const FmsPlan& plan() const override { return plan_; }
    const std::string& status() const override { return plan_.reason; }
    unsigned generation() const override { return generation_; }
    void diagnostics(std::ostream& out, double, bool enabled) const override {
        out << "FMS source=FALCON8X_FPL_DUMP enabled=" << enabled << " bound=" << ready()
            << " pending=" << (deadline_ != 0) << " generation=" << generation_ << " status=" << status() << '\n'
            << "FMS_PLAN origin=" << plan_.origin.airport << " departure_runway=" << plan_.origin.runway
            << " destination=" << plan_.destination.airport << " arrival_runway=" << plan_.destination.runway << '\n';
    }
};

}

const aircraft::Backend& backend() {
    static const aircraft::Backend value{
        "falcon8x", "Aerobask", {}, matches, nullptr,
        [](std::ostream& out, const DataAccess&) { out << "FALCON8X_ADAPTER display_ready=0 fms_source=FALCON8X_FPL_DUMP\n"; },
        nullptr, []() -> std::unique_ptr<FmsSource> { return std::make_unique<FalconFms>(); },
        [](const DataAccess&, int) { return -1; },
        nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, true
    };
    return value;
}
}
