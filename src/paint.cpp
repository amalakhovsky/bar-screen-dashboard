#include "paint.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

#include "config.h"

Canvas::Canvas(double w, double h, double scale) : w_(w), h_(h), scale_(scale) {
    s_ = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, std::max(1, int(std::ceil(w * scale))), std::max(1, int(std::ceil(h * scale))));
    cr_ = cairo_create(s_);
    cairo_scale(cr_, scale, scale);
    cairo_font_options_t *o = cairo_font_options_create();
    cairo_font_options_set_antialias(o, CAIRO_ANTIALIAS_GRAY);
    cairo_font_options_set_hint_style(o, CAIRO_HINT_STYLE_NONE);
    cairo_font_options_set_hint_metrics(o, CAIRO_HINT_METRICS_OFF);
    cairo_set_font_options(cr_, o);
    cairo_font_options_destroy(o);
}
Canvas::~Canvas() {
    cairo_destroy(cr_);
    cairo_surface_destroy(s_);
}

PangoLayout *Canvas::layout(const std::string &text, const Style &st, double maxW) {
    PangoLayout *l = pango_cairo_create_layout(cr_);
    PangoFontDescription *d = pango_font_description_from_string("Noto Sans, sans-serif");
    pango_font_description_set_absolute_size(d, st.px * PANGO_SCALE);
    pango_font_description_set_weight(d, PangoWeight(st.weight));
    pango_layout_set_font_description(l, d);
    pango_font_description_free(d);
    pango_layout_set_text(l, text.c_str(), int(text.size()));
    PangoAttrList *a = pango_attr_list_new();
    if (st.spacing) pango_attr_list_insert(a, pango_attr_letter_spacing_new(int(st.spacing * PANGO_SCALE)));
    if (st.tabular) pango_attr_list_insert(a, pango_attr_font_features_new("tnum"));
    pango_layout_set_attributes(l, a);
    pango_attr_list_unref(a);
    if (maxW >= 0) {
        pango_layout_set_width(l, int(maxW * PANGO_SCALE));
        pango_layout_set_ellipsize(l, PANGO_ELLIPSIZE_END);
    }
    return l;
}

Canvas::Size Canvas::measure(const std::string &t, const Style &st, double maxW) {
    PangoLayout *l = layout(t, st, maxW);
    pango_layout_set_single_paragraph_mode(l, TRUE);
    PangoRectangle r;
    pango_layout_get_extents(l, nullptr, &r);
    g_object_unref(l);
    return {double(r.width) / PANGO_SCALE, double(r.height) / PANGO_SCALE};
}

Canvas::Size Canvas::text(double x, double y, const std::string &t, const Style &st, double maxW) {
    PangoLayout *l = layout(t, st, maxW);
    pango_layout_set_single_paragraph_mode(l, TRUE);
    cairo_set_source_rgba(cr_, st.color.r, st.color.g, st.color.b, st.color.a);
    cairo_move_to(cr_, x, y);
    pango_cairo_show_layout(cr_, l);
    PangoRectangle r;
    pango_layout_get_extents(l, nullptr, &r);
    g_object_unref(l);
    return {double(r.width) / PANGO_SCALE, double(r.height) / PANGO_SCALE};
}

double Canvas::paragraph(double x, double y, const std::string &t, const Style &st, double maxW, int lines, double lineHeight, bool draw) {
    PangoLayout *l = layout(t, st, maxW);
    pango_layout_set_wrap(l, PANGO_WRAP_WORD_CHAR);
    pango_layout_set_height(l, -lines);
    const int n = std::min(lines, pango_layout_get_line_count(l));
    if (draw) {
        cairo_set_source_rgba(cr_, st.color.r, st.color.g, st.color.b, st.color.a);
        for (int i = 0; i < n; i++) {
            PangoLayoutLine *line = pango_layout_get_line_readonly(l, i);
            PangoRectangle r;
            pango_layout_line_get_extents(line, nullptr, &r);
            const double asc = -double(r.y) / PANGO_SCALE, h = double(r.height) / PANGO_SCALE;
            cairo_move_to(cr_, x, y + i * lineHeight + (lineHeight - h) / 2 + asc);
            pango_cairo_show_layout_line(cr_, line);
        }
    }
    g_object_unref(l);
    return n * lineHeight;
}

void Canvas::roundRect(double x, double y, double w, double h, double r) {
    cairo_new_sub_path(cr_);
    cairo_arc(cr_, x + w - r, y + r, r, -M_PI / 2, 0);
    cairo_arc(cr_, x + w - r, y + h - r, r, 0, M_PI / 2);
    cairo_arc(cr_, x + r, y + h - r, r, M_PI / 2, M_PI);
    cairo_arc(cr_, x + r, y + r, r, M_PI, 1.5 * M_PI);
    cairo_close_path(cr_);
}

void Canvas::calendarIcon(double x, double y, double size, const Color &c) {   // same as the panel widget's, on a 22 px grid
    cairo_save(cr_);
    cairo_translate(cr_, x, y);
    cairo_scale(cr_, size / 22, size / 22);
    cairo_set_source_rgba(cr_, c.r, c.g, c.b, c.a);
    cairo_set_fill_rule(cr_, CAIRO_FILL_RULE_EVEN_ODD);
    roundRect(2, 4, 18, 16, 1.8);
    cairo_rectangle(cr_, 4, 9, 14, 9);
    cairo_rectangle(cr_, 6.5, 11, 3, 3);
    cairo_fill(cr_);
    cairo_rectangle(cr_, 6, 1.5, 2, 2.5);
    cairo_rectangle(cr_, 14, 1.5, 2, 2.5);
    cairo_fill(cr_);
    cairo_restore(cr_);
}

void blurAlpha(std::vector<uint8_t> &a, int w, int h, double sigma) {   // three box passes ~ Gaussian
    const int r = std::max(1, int(std::lround(sigma * 0.94)));
    std::vector<uint8_t> b(a.size());
    auto pass = [r](const uint8_t *src, uint8_t *dst, int n, int step) {
        int sum = 0;
        const int len = 2 * r + 1;
        for (int i = -r; i <= r; i++) sum += i >= 0 && i < n ? src[i * step] : 0;
        for (int i = 0; i < n; i++) {
            dst[i * step] = uint8_t(sum / len);
            if (i - r >= 0) sum -= src[(i - r) * step];
            if (i + r + 1 < n) sum += src[(i + r + 1) * step];
        }
    };
    for (int k = 0; k < 3; k++) {
        for (int y = 0; y < h; y++) pass(&a[size_t(y) * w], &b[size_t(y) * w], w, 1);
        for (int x = 0; x < w; x++) pass(&b[x], &a[x], h, w);
    }
}

void Canvas::shadow(double dy, double sigma, double alpha) {
    cairo_surface_flush(s_);
    const int w = cairo_image_surface_get_width(s_), h = cairo_image_surface_get_height(s_), st = cairo_image_surface_get_stride(s_);
    uint8_t *px = cairo_image_surface_get_data(s_);
    std::vector<uint8_t> a(size_t(w) * h);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) a[size_t(y) * w + x] = reinterpret_cast<uint32_t *>(px + y * st)[x] >> 24;
    blurAlpha(a, w, h, sigma * scale_);
    const int off = int(std::lround(dy * scale_));
    for (int y = 0; y < h; y++) {
        auto *row = reinterpret_cast<uint32_t *>(px + y * st);
        for (int x = 0; x < w; x++) {
            const int sy = y - off;
            const double sh = sy >= 0 && sy < h ? a[size_t(sy) * w + x] * alpha : 0;
            const uint32_t top = row[x] >> 24;
            const uint32_t under = uint32_t(sh * (255 - top) / 255 + 0.5);        // black, so only alpha grows
            row[x] = (row[x] & 0xffffff) | std::min(255u, top + under) << 24;
        }
    }
    cairo_surface_mark_dirty(s_);
}

void Layer::upload(const Canvas &c, double x_, double y_, double w_, double h_) {
    x = x_; y = y_; w = w_; h = h_;
    cairo_surface_flush(c.surface());
    if (!tex) glGenTextures(1, &tex);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, tex);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, cairo_image_surface_get_stride(c.surface()) / 4);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, cairo_image_surface_get_width(c.surface()), cairo_image_surface_get_height(c.surface()),
                 0, GL_BGRA, GL_UNSIGNED_INT_8_8_8_8_REV, cairo_image_surface_get_data(c.surface()));
    glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
    for (auto p : {GL_TEXTURE_MIN_FILTER, GL_TEXTURE_MAG_FILTER}) glTexParameteri(GL_TEXTURE_2D, p, GL_LINEAR);
    for (auto p : {GL_TEXTURE_WRAP_S, GL_TEXTURE_WRAP_T}) glTexParameteri(GL_TEXTURE_2D, p, GL_CLAMP_TO_EDGE);
}
void Layer::destroy() {
    if (tex) glDeleteTextures(1, &tex);
    *this = Layer{};
}

GLuint makeProgram(const char *vertex, const char *fragment) {
    const GLuint p = glCreateProgram();
    for (auto [type, src] : {std::pair{GL_VERTEX_SHADER, vertex}, std::pair{GL_FRAGMENT_SHADER, fragment}}) {
        const GLuint s = glCreateShader(type);
        glShaderSource(s, 1, &src, nullptr);
        glCompileShader(s);
        GLint ok = 0;
        glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
        if (!ok) {
            char log[2048];
            glGetShaderInfoLog(s, sizeof log, nullptr, log);
            logf("shader: %s", log);
        }
        glAttachShader(p, s);
        glDeleteShader(s);
    }
    glLinkProgram(p);
    return p;
}
