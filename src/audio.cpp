#include "audio.h"

#include <glib.h>

#include <algorithm>
#include <cmath>

#include "config.h"

static Audio *self(void *p) { return static_cast<Audio *>(p); }

Audio::Audio() {
    loop_ = pa_glib_mainloop_new(nullptr);
    delay_.assign(size_t(kRate * kBluetoothDelay) * 2, 0.f);
    mono_.assign(kFft, 0.f);
    window_.resize(kFft);
    re_.resize(kFft);
    im_.resize(kFft);
    smooth_.assign(kFft / 2, 0.f);
    bands_.assign(kFft / 2, 0.f);
    for (int i = 0; i < kFft; i++) {                // Blackman, as in Web Audio
        const double x = 2 * M_PI * i / kFft;
        window_[i] = float(0.42 - 0.5 * std::cos(x) + 0.08 * std::cos(2 * x));
    }
    connect();
}

Audio::~Audio() {
    if (retryTimer_) g_source_remove(retryTimer_);
    if (watchTimer_) g_source_remove(watchTimer_);
    closeStream();
    if (ctx_) {
        pa_context_set_state_callback(ctx_, nullptr, nullptr);
        pa_context_disconnect(ctx_);
        pa_context_unref(ctx_);
    }
    pa_glib_mainloop_free(loop_);
}

void Audio::retry(int ms) {
    if (retryTimer_) return;
    retryTimer_ = g_timeout_add(ms, [](gpointer p) -> gboolean {
        auto *a = self(p);
        a->retryTimer_ = 0;
        if (!a->ready_) a->connect();
        else a->openStream();
        return G_SOURCE_REMOVE;
    }, this);
}

void Audio::connect() {
    if (ctx_) {
        closeStream();
        pa_context_set_state_callback(ctx_, nullptr, nullptr);
        pa_context_unref(ctx_);
    }
    ctx_ = pa_context_new(pa_glib_mainloop_get_api(loop_), "Bar screen dashboard");
    pa_context_set_state_callback(ctx_, [](pa_context *c, void *p) {
        auto *a = self(p);
        switch (pa_context_get_state(c)) {
        case PA_CONTEXT_READY:
            a->ready_ = true;
            pa_context_set_subscribe_callback(c, [](pa_context *, pa_subscription_event_type_t, uint32_t, void *q) {
                self(q)->askServer(); }, a);
            if (auto *o = pa_context_subscribe(c, PA_SUBSCRIPTION_MASK_SERVER, nullptr, nullptr)) pa_operation_unref(o);
            a->askServer();
            break;
        case PA_CONTEXT_FAILED:
        case PA_CONTEXT_TERMINATED:
            a->ready_ = false;
            a->retry(3000);
            break;
        default: break;
        }
    }, this);
    if (pa_context_connect(ctx_, nullptr, PA_CONTEXT_NOAUTOSPAWN, nullptr) < 0) retry(3000);
}

void Audio::askServer() {
    auto *o = pa_context_get_server_info(ctx_, [](pa_context *, const pa_server_info *i, void *p) {
        auto *a = self(p);
        const std::string sink = i && i->default_sink_name ? i->default_sink_name : "";
        if (sink == a->sink_ && a->stream_) return;
        a->sink_ = sink;
        a->bluetooth_ = sink.rfind("bluez_output", 0) == 0;
        a->closeStream();
        a->openStream();
    }, this);
    if (o) pa_operation_unref(o);
}

void Audio::closeStream() {
    if (!stream_) return;
    pa_stream_set_state_callback(stream_, nullptr, nullptr);
    pa_stream_set_read_callback(stream_, nullptr, nullptr);
    pa_stream_disconnect(stream_);
    pa_stream_unref(stream_);
    stream_ = nullptr;
    level_ = 0;
}

void Audio::openStream() {
    if (!active_ || !ready_ || stream_ || sink_.empty()) return;
    const pa_sample_spec spec = {PA_SAMPLE_FLOAT32NE, kRate, 2};
    stream_ = pa_stream_new(ctx_, "visualizer", &spec, nullptr);
    if (!stream_) return retry(3000);
    pa_stream_set_state_callback(stream_, [](pa_stream *s, void *p) {
        const auto st = pa_stream_get_state(s);
        if (st != PA_STREAM_FAILED && st != PA_STREAM_TERMINATED) return;
        // The output went away (HDMI asleep, headphones off): try again shortly.
        auto *a = self(p);
        pa_stream_set_state_callback(s, nullptr, nullptr);
        pa_stream_set_read_callback(s, nullptr, nullptr);
        pa_stream_unref(s);
        a->stream_ = nullptr;
        a->level_ = 0;
        a->retry(1500);
    }, this);
    pa_stream_set_read_callback(stream_, [](pa_stream *s, size_t, void *p) {
        const void *d = nullptr;
        size_t n = 0;
        while (pa_stream_readable_size(s) > 0 && pa_stream_peek(s, &d, &n) == 0 && n > 0) {
            if (d) self(p)->received(static_cast<const float *>(d), int(n / (2 * sizeof(float))));
            pa_stream_drop(s);
        }
    }, this);
    pa_buffer_attr attr;
    attr.maxlength = attr.tlength = attr.prebuf = attr.minreq = uint32_t(-1);
    attr.fragsize = 1024 * 2 * sizeof(float);          // about 21 ms
    const std::string src = sink_ + ".monitor";
    if (pa_stream_connect_record(stream_, src.c_str(), &attr,
            pa_stream_flags_t(PA_STREAM_ADJUST_LATENCY | PA_STREAM_DONT_MOVE)) < 0) {
        closeStream();
        retry(3000);
        return;
    }
    silentSince_ = monotonic();
}

void Audio::setActive(bool on) {
    if (on == active_) return;
    active_ = on;
    if (on) {
        silentWait_ = 8;
        openStream();
        watchTimer_ = g_timeout_add_seconds(2, [](gpointer p) -> gboolean { self(p)->watchdog(); return G_SOURCE_CONTINUE; }, this);
    } else {
        closeStream();
        if (watchTimer_) g_source_remove(watchTimer_);
        watchTimer_ = 0;
        std::fill(delay_.begin(), delay_.end(), 0.f);
        std::fill(mono_.begin(), mono_.end(), 0.f);
        std::fill(smooth_.begin(), smooth_.end(), 0.f);
    }
}

// Something plays but we hear nothing: the source may be a leftover. Reopen it, less and
// less often (it may just be a muted video).
void Audio::watchdog() {
    if (level_ > 1e-4f) {
        silentSince_ = monotonic();
        silentWait_ = 8;
    } else if (stream_ && monotonic() - silentSince_ > silentWait_) {
        silentWait_ = std::min(120.0, silentWait_ * 2);
        closeStream();
        openStream();
    }
}

void Audio::received(const float *s, int frames) {
    double sum = 0;
    for (int i = 0; i < frames * 2; i++) sum += double(s[i]) * s[i];
    level_ = float(std::sqrt(sum / std::max(1, frames * 2)));
    if (!bluetooth_) return deliver(s, frames);
    static thread_local std::vector<float> out;
    out.resize(size_t(frames) * 2);
    for (int i = 0; i < frames * 2; i++) {
        out[i] = delay_[delayPos_];
        delay_[delayPos_] = s[i];
        delayPos_ = (delayPos_ + 1) % delay_.size();
    }
    deliver(out.data(), frames);
}

void Audio::deliver(const float *s, int frames) {
    for (int i = 0; i < frames; i++) {
        mono_[monoPos_] = 0.5f * (s[2 * i] + s[2 * i + 1]);
        monoPos_ = (monoPos_ + 1) % kFft;
    }
    if (onSamples) onSamples(s, frames);
}

static void fft(std::vector<float> &re, std::vector<float> &im) {
    const int n = int(re.size());
    static const std::vector<float> tw = [n] {
        std::vector<float> t(n);
        for (int i = 0; i < n / 2; i++) {
            t[2 * i] = float(std::cos(-2 * M_PI * i / n));
            t[2 * i + 1] = float(std::sin(-2 * M_PI * i / n));
        }
        return t;
    }();
    for (int i = 1, j = 0; i < n; i++) {
        int bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) {
            std::swap(re[i], re[j]);
            std::swap(im[i], im[j]);
        }
    }
    for (int len = 2; len <= n; len <<= 1) {
        const int half = len / 2, step = n / len;
        for (int i = 0; i < n; i += len)
            for (int k = 0; k < half; k++) {
                const float wr = tw[2 * k * step], wi = tw[2 * k * step + 1];
                const int a = i + k, b = a + half;
                const float xr = re[b] * wr - im[b] * wi, xi = re[b] * wi + im[b] * wr;
                re[b] = re[a] - xr;
                im[b] = im[a] - xi;
                re[a] += xr;
                im[a] += xi;
            }
    }
}

const std::vector<float> &Audio::spectrum() {
    for (int i = 0; i < kFft; i++) {
        re_[i] = mono_[(monoPos_ + i) % kFft] * window_[i];
        im_[i] = 0;
    }
    fft(re_, im_);
    for (int i = 0; i < kFft / 2; i++) {
        const float mag = std::hypot(re_[i], im_[i]) / kFft;
        smooth_[i] = 0.5f * smooth_[i] + 0.5f * mag;
        const float db = 20 * std::log10(std::max(smooth_[i], 1e-9f));
        bands_[i] = std::clamp((db + 88) / 66.f, 0.f, 1.f);
    }
    return bands_;
}
