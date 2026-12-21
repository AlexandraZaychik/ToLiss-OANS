// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// Adapted from ToLissHUD nd_capture.hpp and nd.hpp.
#include "nd_runway.hpp"
#include <ocradlib.h>
#include <array>
#include <memory>
#include <cstdint>
#include <windows.h>
#include <GL/gl.h>
#include <XPLMDisplay.h>
#include <XPLMProcessing.h>
#include <XPLMDataAccess.h>
#include <XPLMUtilities.h>
#include <mutex>
#include <condition_variable>
#include <thread>

namespace oans::toliss {
// Measured on both sides of the ToLiss A320 4096 x 4096 lit panel.
// Input is GL_RGBA, bottom row first. No screen or camera coordinates.
struct NdStrip {
    static constexpr int x=1000, w=280, h=53, panel=4096;
    static constexpr int top[2]={505,1262};
    std::array<unsigned char,w*h*4> rgba{};
};

inline std::string readNd(const NdStrip& input) {
    std::array<unsigned char,NdStrip::w*NdStrip::h> green{};
    unsigned peak=0;
    for(int y=0;y<NdStrip::h;++y) for(int x=0;x<NdStrip::w;++x) {
        const auto* p=&input.rgba[((NdStrip::h-1-y)*NdStrip::w+x)*4];
        unsigned v=std::max(0,int(p[1])-std::max(p[0],p[2]));
        peak=std::max(peak,v);
        green[y*NdStrip::w+x]=static_cast<unsigned char>(v);
    }
    if(peak<20) return {};
    std::unique_ptr<OCRAD_Descriptor,decltype(&OCRAD_close)> handle(OCRAD_open(),OCRAD_close);
    auto* d=handle.get();
    OCRAD_Pixmap pix{green.data(),NdStrip::h,NdStrip::w,OCRAD_greymap};
    if(!d || OCRAD_set_image(d,&pix,true) || OCRAD_set_threshold(d,255-int(peak*0.45)) ||
       OCRAD_recognize(d,false) || OCRAD_result_blocks(d)!=1 || OCRAD_result_lines(d,0)!=1) return {};
    auto* line=OCRAD_result_line(d,0,0);
    if(!line) return {};
    return line;
}

// The lit panel is still black at Gauges/after on the tested ToLiss A320.
// Remember that pass's FBO and read it at Window/before, after the instruments
// have rendered. Never change the draw FBO or read the desktop back buffer.
struct NdCapture {
    using Bind=void (APIENTRY *)(GLenum,GLuint);
    using Exists=GLboolean (APIENTRY *)(GLuint);
    using Check=GLenum (APIENTRY *)(GLenum);
    Bind bind=nullptr;
    Exists exists=nullptr;
    Check check=nullptr;
    HGLRC context=nullptr;
    GLint viewport[4]{},fbo=0;
    double next=0,marked=0;
    XPLMDataRef renderType=nullptr;
    bool registered=false,diagnosed=false;
    struct Hook { NdCapture* owner; };
    Hook gauges{this},window{this};
    struct Sample {
        double time;
        unsigned generation;
        NdStrip sides[2];
    };
    std::mutex mutex;
    std::condition_variable wake;
    std::unique_ptr<Sample> queued;
    std::thread worker;
    bool stopping=false;
    unsigned generation=0;
    double deadline=0;
    std::string confirmed;
    ~NdCapture() { stop(); }

    template<class T> static T proc(const char* name) {
        auto p=wglGetProcAddress(name);
        auto addr=reinterpret_cast<uintptr_t>(p);
        return addr>3 && addr!=UINTPTR_MAX ? reinterpret_cast<T>(p) : nullptr;
    }
    void mark(double now) {
        if(XPLMGetDatai(renderType)!=2) return;
        fbo=0;
        auto current=wglGetCurrentContext();
        if(!current) return;
        if(current!=context) {
            context=current;
            bind=proc<Bind>("glBindFramebuffer");
            exists=proc<Exists>("glIsFramebuffer");
            check=proc<Check>("glCheckFramebufferStatus");
        }
        glGetIntegerv(GL_VIEWPORT,viewport);
        if(!bind || !exists || !check || viewport[2]!=NdStrip::panel || viewport[3]!=NdStrip::panel) {
            if(!diagnosed) XPLMDebugString("[OANS] ND capture unavailable: expected 4096 lit panel and read FBO support.\n");
            diagnosed=true;
            next=now+5;
            return;
        }
        glGetIntegerv(0x8ca6,&fbo); // GL_DRAW_FRAMEBUFFER_BINDING
        marked=now;
    }
    void capture(double now) {
        if(!fbo) return;
        const auto id=static_cast<GLuint>(fbo);
        fbo=0;
        next=now+.75;
        if(now<marked || now-marked>.25 || context!=wglGetCurrentContext() || !exists(id)) return;
        constexpr GLenum read=0x8ca8;
        GLint old=0,pack=0;
        glGetIntegerv(0x8caa,&old); // GL_READ_FRAMEBUFFER_BINDING
        glGetIntegerv(0x88ed,&pack); // GL_PIXEL_PACK_BUFFER_BINDING
        if(pack) return;
        auto input=std::make_unique<Sample>();
        input->time=now; input->generation=generation;
        bind(read,id);
        GLint bound=0;
        glGetIntegerv(0x8caa,&bound);
        bool ok=GLuint(bound)==id && check(read)==0x8cd5;
        if(ok) {
            glPushClientAttrib(GL_CLIENT_PIXEL_STORE_BIT);
            glPixelStorei(GL_PACK_ALIGNMENT,1);
            glPixelStorei(GL_PACK_ROW_LENGTH,0);
            glPixelStorei(GL_PACK_SKIP_ROWS,0);
            glPixelStorei(GL_PACK_SKIP_PIXELS,0);
            for(int side=0;side<2;++side)
                glReadPixels(viewport[0]+NdStrip::x,viewport[1]+NdStrip::panel-NdStrip::top[side]-NdStrip::h,
                    NdStrip::w,NdStrip::h,GL_RGBA,GL_UNSIGNED_BYTE,input->sides[side].rgba.data());
            glPopClientAttrib();
        }
        bind(read,old);
        if(!ok) return;
        { std::lock_guard guard(mutex); queued=std::move(input); }
        wake.notify_one();
    }
    static int callback(XPLMDrawingPhase phase,int,void* ref) noexcept {
        auto& self=*static_cast<Hook*>(ref)->owner;
        try {
            if(!self.deadline) return 1;
            double now=XPLMGetElapsedTime();
            if(now<self.next || now>self.deadline) return 1;
            if(phase==xplm_Phase_Gauges) self.mark(now);
            else self.capture(now);
        } catch(...) { self.fbo=0; }
        return 1;
    }
    void run() {
        std::string previous;
        unsigned lastGeneration=0;
        double lastTime=0;
        for(;;) {
            std::unique_ptr<Sample> input;
            {
                std::unique_lock guard(mutex);
                wake.wait(guard,[&]{return stopping || queued;});
                if(stopping) return;
                input=std::move(queued);
            }
            try {
                auto runway=ndRunway(readNd(input->sides[0]),readNd(input->sides[1]));
                if(!runway.empty() && lastGeneration==input->generation &&
                   input->time-lastTime<=3 && runway==previous) {
                    std::lock_guard guard(mutex);
                    if(input->generation==generation)confirmed=runway;
                }
                previous=std::move(runway);
                lastGeneration=input->generation;
                lastTime=input->time;
            } catch(...) { previous.clear(); }
        }
    }
    void reset() {
        std::lock_guard guard(mutex);
        ++generation;queued.reset();confirmed.clear();
        deadline=next=0;fbo=0;
    }
    std::string result() {
        std::lock_guard guard(mutex);
        return confirmed;
    }
    bool start(double now) {
        reset();
        deadline=now+4;
        if(registered)return true;
        context=nullptr; stopping=false; diagnosed=false;
        renderType=XPLMFindDataRef("sim/graphics/view/panel_render_type");
        if(!renderType || !XPLMRegisterDrawCallback(callback,xplm_Phase_Gauges,0,&gauges)) return false;
        if(!XPLMRegisterDrawCallback(callback,xplm_Phase_Window,1,&window)) {
            XPLMUnregisterDrawCallback(callback,xplm_Phase_Gauges,0,&gauges);
            return false;
        }
        registered=true;
        try { worker=std::thread(&NdCapture::run,this); }
        catch(...) { stop(); return false; }
        return true;
    }
    void stop() {
        reset();
        if(!registered) return;
        XPLMUnregisterDrawCallback(callback,xplm_Phase_Gauges,0,&gauges);
        XPLMUnregisterDrawCallback(callback,xplm_Phase_Window,1,&window);
        registered=false;
        { std::lock_guard guard(mutex); stopping=true; queued.reset(); }
        wake.notify_one();
        if(worker.joinable()) worker.join();
    }
};
}
