#include "ui/Ui.hpp"

#include <algorithm>
#include <cmath>

#include "core/Config.hpp"
#include "core/Platform.hpp"
#include "scenes/Ctx.hpp"

namespace liq {

void Ui::bind(Ctx* c) {
    c_ = c;
    mobile_ = platform::isMobile();
}

void Ui::beginFrame() {
    fidx_ = 0;
    prevRects_.swap(rects_);
    rects_.clear();
}

bool Ui::sameRect(const Rect& a, const Rect& b) {
    constexpr float kTol = 2.f;  // a button may move by a pixel or two between frames (scroll, slide-in, shake)
    return std::fabs(a.x0 - b.x0) <= kTol && std::fabs(a.y0 - b.y0) <= kTol && std::fabs(a.x1 - b.x1) <= kTol &&
           std::fabs(a.y1 - b.y1) <= kTol;
}

// Distance from a point to a rectangle; 0 when the point is inside it.
float Ui::distToRect(float px, float py, float x, float y, float w, float h) {
    const float dx = px < x ? x - px : (px > x + w ? px - (x + w) : 0.f);
    const float dy = py < y ? y - py : (py > y + h ? py - (y + h) : 0.f);
    return std::sqrt(dx * dx + dy * dy);
}

bool Ui::overWidget(float x, float y) const {
    for (const auto* v : {&rects_, &prevRects_})
        for (const Rect& r : *v)
            if (x >= r.x0 && x < r.x1 && y >= r.y0 && y < r.y1) return true;
    return false;
}

void Ui::endFrame() {
    const int n = fidx_;
    if (n > 0) {
        if (c_->in.dn) focus_ = (focus_ + 1) % n;
        if (c_->in.up) focus_ = (focus_ + n - 1) % n;
        if (focus_ >= n) focus_ = 0;
    }
    if (c_->in.released) pressValid_ = false;
    if (bestValid_) {  // the press goes to the widget it hit best
        pressValid_ = true;
        pressRect_ = bestRect_;
    }
    bestValid_ = false;
    bestTier_ = 2;
    bestDist_ = 1e9f;
}

float Ui::mx(float x, float w) const { return (c_->loc.rtl() != mirror_) ? cfg::kW - x - w : x; }
Align Ui::start() const { return c_->loc.rtl() ? Align::Right : Align::Left; }

void Ui::panel(float x, float y, float w, float h) {
    const Theme& t = *c_->theme;
    c_->gfx.panel(x, y, w, h, t.panel, t.panelHi, t.panelLo, t.ink);
}

Ui::Hit Ui::hit(float x, float y, float w, float h, bool enabled, bool focusable) {
    Input& in = c_->in;
    Hit r{};
    // Invisible touch margin. A phone screen is ~7 cm wide for 270 logical pixels, so a 15 px button is only ~4 mm tall:
    // on phones every button gets a hit area of at least kMinTouch px (about 8 mm) in each direction.
    const bool mob = mobile_;
    const float m = mob ? (c_->save.bigTouch ? 8.f : 4.f) : 0.f;
    const float minT = mob ? (c_->save.bigTouch ? 40.f : 34.f) : 0.f;
    const float mxm = std::max(m, (minT - w) * 0.5f), mym = std::max(m, (minT - h) * 0.5f);
    const float x0 = x - mxm, y0 = y - mym, x1 = x + w + mxm, y1 = y + h + mym;
    rects_.push_back({x0, y0, x1, y1});
    // Which widget a press belongs to. Margins of neighbouring buttons overlap, so the press goes to the widget whose
    // visible button is nearest: a touch on a visible button always wins over a neighbour's invisible margin, and in
    // the gap between two buttons the closer one takes it. Only one widget can win.
    if (enabled && in.pressed && in.mx >= x0 && in.mx < x1 && in.my >= y0 && in.my < y1) {
        const float d = distToRect(in.mx, in.my, x, y, w, h);
        const int tier = d <= 0.f ? 0 : 1;
        if (tier < bestTier_ || (tier == bestTier_ && d < bestDist_)) {
            bestTier_ = tier;
            bestDist_ = d;
            bestRect_ = {x0, y0, x1, y1};
            bestValid_ = true;
        }
    }
    const Rect self{x0, y0, x1, y1};
    const bool owner = pressValid_ && sameRect(pressRect_, self);  // the press started on this widget
    r.hover = enabled && in.mx >= x0 && in.mx < x1 && in.my >= y0 && in.my < y1;
    if (focusable && enabled) r.focus = (fidx_++ == focus_);
    r.held = enabled && owner && in.down;
    if (mobile_ && !in.down) r.hover = false;  // no finger, no hover: the last touched button must not stay lit
    // A tap may roll a few pixels between touch-down and touch-up: on phones the release only has to land near
    // the button the press started on.
    const float rx = mob ? mxm + 8.f : m, ry = mob ? mym + 8.f : m;
    const bool nearUp = enabled && in.mx >= x - rx && in.mx < x + w + rx && in.my >= y - ry && in.my < y + h + ry;
    if (enabled && in.released && nearUp && owner) r.click = true;
    if (enabled && r.focus && in.confirm) r.click = true;
    return r;
}

bool Ui::button(const std::string& label, float x, float y, float w, float h, bool enabled, bool focusable,
                BtnStyle style) {
    const Theme& t = *c_->theme;
    Gfx& g = c_->gfx;
    const Hit s = hit(x, y, w, h, enabled, focusable);

    Color fill = style == BtnStyle::Primary ? t.accent : t.panel;
    Color hi = style == BtnStyle::Primary ? mix(t.accent, rgb(0xffffff), 0.45f) : t.panelHi;
    Color lo = style == BtnStyle::Primary ? t.accentDark : t.panelLo;
    Color txt = style == BtnStyle::Primary ? t.ink : t.text;
    if (!enabled) {
        fill = mix(t.panel, t.sky[2], 0.55f);
        hi = lo = fill;
        txt = t.dim;
    } else if (s.held) {
        std::swap(hi, lo);
        fill = mix(fill, t.ink, 0.18f);
    } else if (s.hover || s.focus) {
        fill = mix(fill, rgb(0xffffff), 0.10f);
    }
    g.panel(x, y, w, h, fill, hi, lo, s.focus ? t.accent : t.ink);
    if (s.focus) g.border(x - 1, y - 1, w + 2, h + 2, 1, withAlpha(t.accent, 255));
    const float ty = y + h / 2.f + (s.held ? 1.f : 0.f);
    if (!label.empty()) g.text(label, x + w / 2.f, ty, 1, txt, Align::Center);
    if (s.click) c_->audio.play(Sfx::Click);
    return s.click;
}

bool Ui::iconButton(IconId icon, float x, float y, float w, float h, bool enabled, bool focusable) {
    const Theme& t = *c_->theme;
    Gfx& g = c_->gfx;
    const Hit s = hit(x, y, w, h, enabled, focusable);
    Color fill = t.panel, hi = t.panelHi, lo = t.panelLo;
    if (!enabled) {
        fill = mix(t.panel, t.sky[2], 0.55f);
        hi = lo = fill;
    } else if (s.held) {
        std::swap(hi, lo);
        fill = mix(fill, t.ink, 0.18f);
    } else if (s.hover || s.focus) {
        fill = mix(fill, rgb(0xffffff), 0.10f);
    }
    g.panel(x, y, w, h, fill, hi, lo, s.focus ? t.accent : t.ink);
    const IconDef& d = iconDef(icon);
    g.icon(icon, x + float((int(w) - d.w) / 2), y + float((int(h) - d.h) / 2) + (s.held ? 1.f : 0.f),
           enabled ? t.text : t.dim);
    if (s.click) c_->audio.play(Sfx::Click);
    return s.click;
}

int Ui::stepper(float x, float y, float w, float h, const std::string& value, bool bitmapValue) {
    const Theme& t = *c_->theme;
    int dir = 0;
    const float bw = h;  // square arrow buttons
    if (iconButton(IconId::Left, x, y, bw, h, true, true)) dir = -1;
    if (iconButton(IconId::Right, x + w - bw, y, bw, h, true, true)) dir = +1;
    if (bitmapValue) c_->gfx.number(value, x + w / 2.f, y + h / 2.f, 1, t.text, Align::Center);
    else c_->gfx.text(value, x + w / 2.f, y + h / 2.f, 1, t.text, Align::Center);
    return dir;
}

void Ui::paragraph(const std::string& s, float x, float y, float w, int scale, Color col, Align a) {
    const float line = float(c_->gfx.lineH(scale));
    const float ax = a == Align::Left ? x : (a == Align::Center ? x + w / 2 : x + w);
    for (const auto& l : c_->gfx.wrap(s, w, scale)) {
        c_->gfx.text(l, ax, y, scale, col, a);
        y += line;
    }
}

}  // namespace liq
