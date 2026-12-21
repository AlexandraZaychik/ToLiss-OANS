#pragma once
#include "mcdu.hpp"
#ifdef _WIN32
#include "nd_capture.hpp"
#endif
#include "fms_source.hpp"
#include "fms_light_capture.hpp"
#include <XPLMDataAccess.h>
#include <XPLMUtilities.h>
#include <vector>
#include <array>

namespace oans::toliss {
class McduFmsPort final : public FmsSource {
public:
    FmsSampler sampler{false};
    FmsAutoCapture automatic;
    void set_light_mode(bool enabled) override {light_mode_=enabled;}
    bool bind() override;
    void bind_activity() override;
    const std::string& major_page(int unit) const {return major_pages_.at(unit-1);}
    void reset_tracking() override {major_pages_={"DATA","DATA"};mcdu2_operated_=false;}
    void tick(double now,bool usable) override;
    void tick_direct(double now,bool usable) override;
    void clear(bool restore) override;
    bool ready() const override {return !text_.empty();}
    const FmsPlan& plan() const override {
#ifdef _WIN32
        if(nd_plan_.observed&&nd_source_==sampler.generation()&&sampler.plan().destination.runway.empty())
            return nd_plan_;
#endif
        return sampler.plan();
    }
    const std::string& status() const override {return sampler.status();}
    unsigned generation() const override {return sampler.generation()+nd_changes_;}
    void diagnostics(std::ostream&,double now,bool enabled) const override;
private:
    unsigned nd_changes_=0;
#ifdef _WIN32
    NdCapture nd_;
    double nd_due_=-1;
    unsigned nd_source_=0;
    FmsPlan nd_plan_;
    std::string nd_airport_;
    void tick_nd(double now,bool usable);
#endif
    bool light_mode_=false,light_request_=false,light_attempt_=false;
    FmsLightCapture lights_;
    std::string light_source_;
    std::map<std::string,XPLMDataRef> text_;
    std::map<std::string,XPLMCommandRef> pages_;
    struct ObservedKey {int unit;std::string major,key;};
    std::map<XPLMCommandRef,ObservedKey> observed_;
    std::array<std::string,2> major_pages_{{"DATA","DATA"}};
    bool issuing_=false;
    bool mcdu2_operated_=false;
    double next_read_=0;
    unsigned generation_seen_=0;
    unsigned auto_attempts_=0;
    std::string trigger_source_,detection_source_;
    struct InitRead {unsigned fields=0,retry=0,trigger_cycle=0;double due=0;};
    std::array<InitRead,2> init_reads_{};
    McduScreen read() const;
    McduScreen read_init(int unit) const;
    void refresh_phase(double now);
    void send(const std::string& suffix);
    void finish_detection(const std::string& result);
    static int activity(XPLMCommandRef,XPLMCommandPhase,void*);
};
}
