#pragma once
// Immediate-mode widgets drawn in the pixel-art style. Buttons are matched by call order
// within a frame; keyboard focus (up/down/confirm) walks the focusable ones.
#include <string>
#include <vector>

#include "core/Types.hpp"
#include "gfx/Icons.hpp"

namespace liq {

struct Ctx;

enum class BtnStyle { Normal, Primary };

class Ui {
public:
    void bind(Ctx* c);
    void setMobile(bool on) { mobile_ = on; }  // phone touch rules (tests can force them)
    void beginFrame();
    void endFrame();
    bool button(const std::string& label, float x, float y, float w, float h, bool enabled = true,
                bool focusable = true, BtnStyle style = BtnStyle::Normal);
    bool iconButton(IconId icon, float x, float y, float w, float h, bool enabled = true, bool focusable = false);
    // [<] value [>] control. Returns -1, 0 or +1.
    int stepper(float x, float y, float w, float h, const std::string& value, bool bitmapValue = false);
    void panel(float x, float y, float w, float h);
    void paragraph(const std::string& s, float x, float y, float w, int scale, Color col, Align a);
    float mx(float x, float w) const;  // mirrors x for RTL layouts (and left-handed HUD)
    void setMirror(bool on) { mirror_ = on; }
    bool mirrored() const { return mirror_; }  // extra mirroring (left-handed game layout)
    Align start() const;               // leading alignment (Left, or Right in RTL)
    void resetFocus() { focus_ = 0; }
    // True when (x, y) is on a widget drawn in this or the previous frame (including its touch margin): the game uses it
    // so that a tap on a button never also aims or drops.
    bool overWidget(float x, float y) const;

private:
    struct Hit {
        bool hover, held, click, focus;
    };
    Hit hit(float x, float y, float w, float h, bool enabled, bool focusable);
    struct Rect { float x0, y0, x1, y1; };
    static bool sameRect(const Rect& a, const Rect& b);
    static float distToRect(float px, float py, float x, float y, float w, float h);
    Ctx* c_ = nullptr;
    bool mirror_ = false;
    bool mobile_ = false;
    int fidx_ = 0, focus_ = 0;
    // The widget that owns the current press, remembered by its touch area (not by draw order). Widgets are drawn in
    // call order, so a row that appears or disappears between the press frame and the release frame shifts every later
    // index; matching the area instead keeps the tap on the button it started on.
    bool pressValid_ = false;
    Rect pressRect_{0, 0, 0, 0};
    // Press resolution of the current frame: the closest visible button, else the closest touch margin.
    bool bestValid_ = false;
    int bestTier_ = 2;  // 0 = inside a visible button, 1 = inside a touch margin
    float bestDist_ = 1e9f;
    Rect bestRect_{0, 0, 0, 0};
    std::vector<Rect> rects_, prevRects_;
};

}  // namespace liq
