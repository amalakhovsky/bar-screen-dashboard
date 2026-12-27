// Text and small pictures, drawn with cairo/pango once and kept as textures.
#pragma once
#include <cairo.h>
#include <pango/pangocairo.h>

#include <string>
#include <vector>

#define GL_GLEXT_PROTOTYPES
#include <GL/glcorearb.h>

struct Color { double r, g, b, a = 1; };
constexpr Color kText{232 / 255., 236 / 255., 246 / 255.};
constexpr Color kDim{143 / 255., 155 / 255., 184 / 255.};

struct Style {
    double px;
    int weight = 400;
    Color color = kText;
    double spacing = 0;            // letter spacing, px
    bool tabular = false;          // equal-width digits
};

// Drawing area in design units (the bar is always 480 of them tall), `scale` pixels each.
class Canvas {
public:
    Canvas(double w, double h, double scale);
    ~Canvas();
    Canvas(const Canvas &) = delete;
    Canvas &operator=(const Canvas &) = delete;
    cairo_t *cr() const { return cr_; }
    cairo_surface_t *surface() const { return s_; }

    struct Size { double w = 0, h = 0; };
    Size measure(const std::string &text, const Style &st, double maxW = -1);
    Size text(double x, double y, const std::string &text, const Style &st, double maxW = -1);   // one line, top left
    double paragraph(double x, double y, const std::string &text, const Style &st, double maxW, int lines, double lineHeight, bool draw);
    void roundRect(double x, double y, double w, double h, double r);
    void calendarIcon(double x, double y, double size, const Color &c);
    // Puts a blurred dark copy of what is drawn so far underneath it.
    void shadow(double dy, double sigma, double alpha);

private:
    PangoLayout *layout(const std::string &text, const Style &st, double maxW);
    double w_, h_, scale_;
    cairo_surface_t *s_;
    cairo_t *cr_;
};

void blurAlpha(std::vector<uint8_t> &a, int w, int h, double sigma);

// A picture on the screen, in design units.
struct Layer {
    GLuint tex = 0;
    double x = 0, y = 0, w = 0, h = 0;
    std::string key;               // what it shows; unchanged key = no redraw
    void upload(const Canvas &c, double x, double y, double w, double h);
    void destroy();
};

GLuint makeProgram(const char *vertex, const char *fragment);
