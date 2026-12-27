// Milkdrop presets through projectM. Two engine instances take turns, so that changing
// preset is a plain slow crossfade (projectM's own transitions include wipes and swirls).
#pragma once
#include <projectM-4/projectM.h>

#include <string>
#include <vector>

#include "paint.h"

class Visualizer {
public:
    static constexpr double kPresetSeconds = 120;   // time on one preset (randomised +/- 25%)
    static constexpr double kBlendSeconds = 8;
    static constexpr double kTargetLuma = 0.28;     // the dimmer aims for this average brightness
    static constexpr double kDarkLuma = 0.035;      // below this it counts as blank...
    static constexpr double kDarkSeconds = 12;      // ...and after this long another preset is picked

    Visualizer(int w, int h, int fps, double cycle);
    ~Visualizer();
    void feed(const float *stereo, int frames);
    void render(double dt);        // draws into textures; uses the window's back buffer as scratch
    void next(double blend);

    GLuint front() const { return slot_[cur_].tex; }
    GLuint back() const { return blend_ < 1 ? slot_[1 - cur_].tex : 0; }
    double mix() const { return blend_; }           // how far `front` has taken over
    double brightness() const { return dim_; }
    double luma() const { return luma_; }
    const std::string &preset() const { return slot_[cur_].preset; }

private:
    struct Slot { projectm_handle pm = nullptr; GLuint tex = 0; std::string preset; };
    void measure();
    int w_, h_;
    double cycle_, blendTime_ = 1, blend_ = 1, left_ = 0, dim_ = 0.8, luma_ = 0, dark_ = 0, sinceMeasure_ = 0;
    int cur_ = 0;
    bool failed_ = false, pboFull_ = false;
    Slot slot_[2];
    std::vector<std::string> presets_, deck_;
    GLuint tinyFbo_ = 0, tinyTex_ = 0, pbo_ = 0, tinyProg_ = 0, vao_ = 0;
};
