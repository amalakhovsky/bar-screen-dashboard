#include "visualizer.h"

#include <EGL/egl.h>
#include <glib.h>

#include <algorithm>
#include <filesystem>

#include "config.h"

namespace fs = std::filesystem;

// projectM's image loader looks functions up through GLX; there is no X11 here, EGL has the same.
extern "C" void (*glXGetProcAddress(const unsigned char *name))() {
    return reinterpret_cast<void (*)()>(eglGetProcAddress(reinterpret_cast<const char *>(name)));
}

static const char *kTinyVs = R"(#version 330 core
out vec2 uv;
void main() { uv = vec2(gl_VertexID & 1, gl_VertexID >> 1); gl_Position = vec4(uv * 2 - 1, 0, 1); })";
static const char *kTinyFs = R"(#version 330 core
in vec2 uv; out vec4 c;
uniform sampler2D a, b; uniform float mixv;
void main() { c = mix(texture(b, uv), texture(a, uv), mixv); })";

Visualizer::Visualizer(int w, int h, int fps, double cycle) : w_(w), h_(h), cycle_(cycle) {
    std::error_code ec;
    for (auto &e : fs::directory_iterator(dataDir() + "/presets", ec))
        if (e.path().extension() == ".milk") presets_.push_back(e.path().string());
    if (presets_.empty()) logf("no presets in %s/presets", dataDir().c_str());

    const std::string tex = dataDir() + "/textures";
    const char *paths[] = {tex.c_str()};
    for (auto &s : slot_) {
        s.pm = projectm_create();
        if (!s.pm) {
            logf("projectM could not start");
            continue;
        }
        projectm_set_texture_search_paths(s.pm, paths, 1);
        projectm_set_window_size(s.pm, w, h);
        projectm_set_mesh_size(s.pm, 48, 36);
        projectm_set_fps(s.pm, fps);
        projectm_set_preset_locked(s.pm, true);
        projectm_set_hard_cut_enabled(s.pm, false);
        projectm_set_preset_switch_failed_event_callback(s.pm, [](const char *file, const char *msg, void *p) {
            logf("preset failed: %s: %s", file ? file : "?", msg ? msg : "?");
            static_cast<Visualizer *>(p)->failed_ = true;
        }, this);
        glGenTextures(1, &s.tex);
        glBindTexture(GL_TEXTURE_2D, s.tex);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB8, w, h, 0, GL_RGB, GL_UNSIGNED_BYTE, nullptr);
        for (auto p : {GL_TEXTURE_MIN_FILTER, GL_TEXTURE_MAG_FILTER}) glTexParameteri(GL_TEXTURE_2D, p, GL_LINEAR);
        for (auto p : {GL_TEXTURE_WRAP_S, GL_TEXTURE_WRAP_T}) glTexParameteri(GL_TEXTURE_2D, p, GL_CLAMP_TO_EDGE);
    }
    glGenVertexArrays(1, &vao_);
    tinyProg_ = makeProgram(kTinyVs, kTinyFs);
    glGenTextures(1, &tinyTex_);
    glBindTexture(GL_TEXTURE_2D, tinyTex_);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 32, 8, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glGenFramebuffers(1, &tinyFbo_);
    glBindFramebuffer(GL_FRAMEBUFFER, tinyFbo_);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tinyTex_, 0);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glGenBuffers(1, &pbo_);
    glBindBuffer(GL_PIXEL_PACK_BUFFER, pbo_);
    glBufferData(GL_PIXEL_PACK_BUFFER, 32 * 8 * 4, nullptr, GL_STREAM_READ);
    glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
    next(0);
}

Visualizer::~Visualizer() {
    for (auto &s : slot_) {
        if (s.pm) projectm_destroy(s.pm);
        glDeleteTextures(1, &s.tex);
    }
    glDeleteTextures(1, &tinyTex_);
    glDeleteFramebuffers(1, &tinyFbo_);
    glDeleteBuffers(1, &pbo_);
    glDeleteVertexArrays(1, &vao_);
    glDeleteProgram(tinyProg_);
}

void Visualizer::feed(const float *s, int frames) {
    for (int i = 0; i < 2; i++)
        if (slot_[i].pm && (i == cur_ || blend_ < 1)) projectm_pcm_add_float(slot_[i].pm, s, frames, PROJECTM_STEREO);
}

// Presets come from a shuffled deck: each one is shown once before any comes back.
void Visualizer::next(double blend) {
    auto &s = slot_[1 - cur_];
    while (s.pm && !presets_.empty()) {
        if (deck_.empty()) {
            deck_ = presets_;
            for (size_t i = deck_.size(); i > 1; i--) std::swap(deck_[i - 1], deck_[size_t(g_random_int_range(0, int(i)))]);
            if (deck_.size() > 1 && fs::path(deck_.back()).stem() == slot_[cur_].preset) std::swap(deck_.front(), deck_.back());
        }
        const std::string file = deck_.back();
        deck_.pop_back();
        failed_ = false;
        projectm_load_preset_file(s.pm, file.c_str(), false);
        if (failed_) {
            presets_.erase(std::remove(presets_.begin(), presets_.end(), file), presets_.end());
            continue;
        }
        s.preset = fs::path(file).stem().string();
        cur_ = 1 - cur_;
        blendTime_ = std::max(blend, 0.001);
        blend_ = blend > 0 ? 0 : 1;
        dark_ = 0;
        logf("preset: %s", s.preset.c_str());
        break;
    }
    left_ = (cycle_ > 0 ? cycle_ : kPresetSeconds) * g_random_double_range(0.75, 1.25);
}

void Visualizer::render(double dt) {
    left_ -= dt;
    if (left_ <= 0) next(cycle_ > 0 ? 1 : kBlendSeconds);
    blend_ = std::min(1.0, blend_ + dt / blendTime_);
    for (int i = 0; i < 2; i++) {
        if (!slot_[i].pm || (i != cur_ && blend_ >= 1)) continue;
        projectm_opengl_render_frame(slot_[i].pm);      // always lands in the back buffer
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, slot_[i].tex);
        glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 0, 0, w_, h_);
    }
    // leave a clean state for our own drawing
    for (GLuint u = 0; u < 16; u++) glBindSampler(u, 0);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    glDisable(GL_SCISSOR_TEST);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
    if ((sinceMeasure_ += dt) >= 0.5) measure();
}

// Some presets wash out to near-white, glaring in a dark room: keep the average near
// kTargetLuma. Reads back last time's 32x8 thumbnail, so the GPU is never waited for.
void Visualizer::measure() {
    glBindBuffer(GL_PIXEL_PACK_BUFFER, pbo_);
    if (pboFull_) {
        if (auto *d = static_cast<const uint8_t *>(glMapBufferRange(GL_PIXEL_PACK_BUFFER, 0, 32 * 8 * 4, GL_MAP_READ_BIT))) {
            double sum = 0;
            for (int i = 0; i < 32 * 8 * 4; i += 4) sum += 0.2126 * d[i] + 0.7152 * d[i + 1] + 0.0722 * d[i + 2];
            glUnmapBuffer(GL_PIXEL_PACK_BUFFER);
            luma_ = sum / (32 * 8) / 255;
            dim_ += (std::clamp(kTargetLuma / std::max(luma_, 0.01), 0.3, 0.8) - dim_) * 0.25;
            dark_ = luma_ < kDarkLuma ? dark_ + sinceMeasure_ : 0;
        }
    }
    sinceMeasure_ = 0;
    glBindFramebuffer(GL_FRAMEBUFFER, tinyFbo_);
    glViewport(0, 0, 32, 8);
    glDisable(GL_BLEND);
    glUseProgram(tinyProg_);
    glBindVertexArray(vao_);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, slot_[1 - cur_].tex);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, slot_[cur_].tex);
    glUniform1i(glGetUniformLocation(tinyProg_, "a"), 0);
    glUniform1i(glGetUniformLocation(tinyProg_, "b"), 1);
    glUniform1f(glGetUniformLocation(tinyProg_, "mixv"), float(blend_));
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    glPixelStorei(GL_PACK_ALIGNMENT, 4);
    glReadPixels(0, 0, 32, 8, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    pboFull_ = true;
    if (dark_ >= kDarkSeconds) {                         // goes black with some songs: move on
        logf("skipped dark preset: %s", preset().c_str());
        next(3);
    }
}
