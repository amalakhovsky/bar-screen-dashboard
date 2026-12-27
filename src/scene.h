// Everything on the bar screen: visualizer, spectrum bars, track info, clock, next event.
#pragma once
#include <memory>
#include <string>

#include "audio.h"
#include "feeds.h"
#include "media.h"
#include "paint.h"
#include "visualizer.h"

class Scene {
public:
    Scene(const Config &cfg, Audio &audio, Media &media, Weather &weather, Events &events);
    ~Scene();
    void open(int w, int h);       // GL context is current
    void close();
    void draw();
    void feed(const float *s, int frames) { if (viz_) viz_->feed(s, frames); }
    double fps() const { return fps_; }
    bool wantsAudio() const { return playing_; }
    void trackChanged();
    bool save(const std::string &png);    // the next frame

private:
    struct Fade {
        double v, seconds;
        bool on = false;
        bool step(double dt) { const double o = v; v = on ? std::min(1.0, v + dt / seconds) : std::max(0.0, v - dt / seconds); return o != v; }
        double operator()() const { return v * v * (3 - 2 * v); }
    };
    void updateState(double now);
    void updateText(double now);
    void updateEvent();
    void paintInfo();
    void paintEvent(Layer &l, const std::string &key, bool idle);
    void drawLayer(const Layer &l, double alpha, double tint = 0);
    void drawRect(double x, double y, double w, double h, double r, const Color &c, double alpha);
    void drawBars(double dt, double alpha);
    std::string clockText(time_t t) const;
    int loc(GLuint p, const char *n) const { return glGetUniformLocation(p, n); }

    Config cfg_;
    Audio &audio_;
    Media &media_;
    Weather &weather_;
    Events &events_;

    int pxW_ = 0, pxH_ = 0;
    double scale_ = 1, W_ = 1920;
    static constexpr double H = 480;
    bool open_ = false, clock24_ = true;
    GLuint vao_ = 0, texProg_ = 0, rectProg_ = 0, vizProg_ = 0, barProg_ = 0, idleProg_ = 0, shadeProg_ = 0;
    std::unique_ptr<Visualizer> viz_;

    Track track_;
    bool playing_ = false, nothing_ = true;
    double pausedSince_ = 0, lastPlaying_ = 0, start_ = 0, last_ = 0, lastText_ = 0, fps_ = 30;
    Fade vizFade_{0, 3}, infoFade_{0, 1.5}, smallFade_{0, 1.5}, idleFade_{0, 2};

    cairo_surface_t *art_ = nullptr;
    std::string artUrl_;
    int artSerial_ = 0;
    Layer info_, times_, clock_, idleClock_, evSmall_, evIdle_, debug_;
    double progressY_ = 0, evSmallW_ = 0, evSmallH_ = 0, evIdleW_ = 0, evIdleH_ = 0;

    struct Ev { bool any = false, now = false; std::string when, title, until; } ev_;
    std::string firedKey_;
    Event focus_;
    double blinkStart_ = -100;

    std::vector<float> bar_, peak_, hold_;
    std::vector<std::pair<int, int>> bins_;
    std::string savePath_;
};
