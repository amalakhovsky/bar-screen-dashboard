// Listens to a digital copy of what the default output plays (its "monitor" source, never
// the microphone), follows changes of the default output, and turns it into spectrum bands.
#pragma once
#include <pulse/pulseaudio.h>
#include <pulse/glib-mainloop.h>

#include <functional>
#include <string>
#include <vector>

class Audio {
public:
    static constexpr int kRate = 48000;
    static constexpr double kBluetoothDelay = 0.20;   // Bluetooth plays late; delay the visuals to match

    Audio();
    ~Audio();
    void setActive(bool on);      // capture only while something is drawn from it
    std::function<void(const float *stereo, int frames)> onSamples;

    // Magnitudes 0..1 (same scale as a Web Audio analyser: -88..-22 dB, smoothing 0.5)
    const std::vector<float> &spectrum();
    static constexpr int kFft = 4096;
    float level() const { return level_; }
    bool bluetooth() const { return bluetooth_; }
    const std::string &sink() const { return sink_; }

private:
    void connect();
    void openStream();
    void closeStream();
    void retry(int ms);
    void askServer();
    void received(const float *s, int frames);
    void deliver(const float *s, int frames);
    void watchdog();

    pa_glib_mainloop *loop_ = nullptr;
    pa_context *ctx_ = nullptr;
    pa_stream *stream_ = nullptr;
    std::string sink_;
    bool ready_ = false, active_ = false, bluetooth_ = false;
    unsigned retryTimer_ = 0, watchTimer_ = 0;
    double silentSince_ = 0, silentWait_ = 8;
    float level_ = 0;

    std::vector<float> delay_;    // stereo ring for the Bluetooth delay
    size_t delayPos_ = 0;
    std::vector<float> mono_;     // last kFft samples, ring
    size_t monoPos_ = 0;
    std::vector<float> window_, re_, im_, smooth_, bands_;
};
