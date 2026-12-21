#pragma once

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace oans::efis_zoom {

inline std::string lower_ascii(std::string text) {
    for (char& c : text)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + ('a' - 'A'));
    return text;
}

struct Attachments {
    std::string icao, name, author;
    std::vector<std::filesystem::path> objects;

    std::filesystem::path find(std::string_view filename) const {
        std::filesystem::path result;
        for (const auto& object : objects) {
            const auto basename = object.filename().u8string();
            if (lower_ascii(std::string(basename.begin(), basename.end())) != filename) continue;
            if (!result.empty() && result != object) return {};
            result = object;
        }
        return result;
    }
};

inline Attachments read_attachments(const std::filesystem::path& acf) {
    Attachments result;
    std::ifstream input(acf, std::ios::binary);
    std::string line;
    while (std::getline(input, line)) {
        if (line.compare(0, 6, "P acf/") != 0 && line.compare(0, 8, "P _obja/") != 0) continue;
        std::istringstream row(line);
        std::string tag, key, value;
        if (!(row >> tag >> key) || !std::getline(row >> std::ws, value)) continue;
        const auto last = value.find_last_not_of(" \t\r");
        if (last == std::string::npos) continue;
        value.resize(last + 1);
        if (key == "acf/_ICAO") result.icao = value;
        else if (key == "acf/_name") result.name = value;
        else if (key == "acf/_author") result.author = value;
        else {
            constexpr std::string_view suffix = "/_v10_att_file_stl";
            if (key.compare(0, 6, "_obja/") != 0 || key.size() <= suffix.size() ||
                key.compare(key.size() - suffix.size(), suffix.size(), suffix) != 0) continue;
            std::replace(value.begin(), value.end(), '\\', '/');
            if (value.front() == '/' || value.find(':') != std::string::npos) continue;
            // ACF attachments are relative to objects/. ToLiss uses ../ for its main cockpit.
            auto path = (std::filesystem::path("objects") / std::filesystem::u8path(value)).lexically_normal();
            if (path.empty() || *path.begin() == "..") continue;
            result.objects.push_back(path);
        }
    }
    return input.eof() && !input.bad() ? result : Attachments{};
}

} // namespace oans::efis_zoom
