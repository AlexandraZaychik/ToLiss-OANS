#pragma once
#include "core.hpp"

namespace oans {
struct TaxiFacade {double height;std::vector<Vec2> ring;};
std::vector<TaxiFacade> read_taxi_facades(const std::filesystem::path& root,
    const IndexEntry& entry,const std::atomic<bool>& cancel);
struct PaintVertex { Vec2 pos,uv; };
struct TaxiPaint { int atlas; std::vector<PaintVertex> vertices; };
struct EasyScene {
    std::vector<TaxiFacade> houses;
    std::vector<TaxiPaint> paint;
    std::vector<char> dds[3];
};
EasyScene read_easy_scene(const std::filesystem::path& root,const IndexEntry& entry,const std::atomic<bool>& cancel);
struct DsfExtraction {
    std::filesystem::path cache;
    std::string note;
    size_t buildings=0,terminals=0,tiles=0;
    std::vector<RampParkingStripe> ramp_stripes;
};
// Called on the building worker only after no usable DSF cache was found.
// Reads enabled scenery and writes a cache for subsequent airport loads.
DsfExtraction extract_runtime_dsf(const std::filesystem::path& root,
                                  const IndexEntry& entry,
                                  const std::filesystem::path& cache_directory,
                                  const std::atomic<bool>& cancel);
std::vector<std::filesystem::path> dsf_scenery_packs(const std::filesystem::path& root);
std::vector<RampParkingStripe> read_ramp_parking_stripes(const std::filesystem::path& root,
    const IndexEntry& entry,const std::atomic<bool>& cancel);
}
