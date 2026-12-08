#pragma once
// Pointer (mouse + one tracked finger) -> per-frame Input edges.
//
// Split out of the main loop so the touch rules are testable without a window. The rules that matter on phones:
//  * one finger drives the pointer; a second finger never steals it and never produces a click;
//  * a finger that disappears without an "up" event (system gesture, palm rejection, notification shade, a lost
//    touch device) is released by validate() instead of leaving the pointer stuck "down" and every later touch ignored;
//  * a cancelled or lost touch never counts as a click (it is released far off-screen);
//  * a re-used finger id while the previous touch is still tracked releases the old touch first;
//  * events are applied one press/release edge per frame so a fast tap is never merged into a single frame;
//  * coordinates are clamped to the logical screen plus a small margin, NaN/inf are discarded;
//  * the queue is bounded: a stalled frame drops expendable "move" events, never edges.
#include <cstdint>
#include <deque>

#include "ui/Input.hpp"

namespace liq {

class Pointer {
public:
    using FingerId = int64_t;
    static constexpr FingerId kNone = -1;
    static constexpr size_t kMaxQueue = 64;

    Pointer(float width, float height) : w_(width), h_(height) {}

    void mouseMove(float x, float y) { push(0, x, y); }
    void mouseDown(float x, float y) { push(1, x, y); }
    void mouseUp(float x, float y) { push(2, x, y); }

    void fingerDown(FingerId id, float x, float y) {
        if (main_ != kNone) {  // a stale touch (its up event was lost) must not block this one
            if (id != main_) return;  // genuine second finger: ignored
            push(2, kOff, kOff);
        }
        main_ = id;
        push(1, x, y);
    }
    void fingerMotion(FingerId id, float x, float y) {
        if (id == main_) push(0, x, y);
    }
    void fingerUp(FingerId id, float x, float y) {
        if (id != main_) return;
        main_ = kNone;
        push(2, x, y);
    }
    // The window lost focus or the app went to the background: nothing may stay pressed.
    void cancelAll(bool pressed) {
        main_ = kNone;
        if (pressed) push(2, kOff, kOff);
    }
    // Call once per frame with a predicate telling whether SDL still reports the finger. When the tracked finger
    // is gone the touch is released off-screen.
    template <class Alive>
    void validate(Alive alive) {
        if (main_ != kNone && !alive(main_)) {
            main_ = kNone;
            push(2, kOff, kOff);
        }
    }
    bool tracking() const { return main_ != kNone; }

    // Applies queued events to `in`, stopping after one press or release.
    void apply(Input& in) {
        for (bool edge = false; !q_.empty() && !edge;) {
            const Ev e = q_.front();
            q_.pop_front();
            if (!finite(e.x) || !finite(e.y)) continue;
            in.mx = clamp(e.x, -40.f, w_ + 40.f);
            in.my = clamp(e.y, -40.f, h_ + 40.f);
            if (e.kind == 1) in.down = in.pressed = edge = true;
            else if (e.kind == 2) {
                in.down = false;
                in.released = edge = true;
            }
        }
        if (q_.size() > kMaxQueue) {
            std::deque<Ev> keep;
            for (const Ev& e : q_)
                if (e.kind != 0) keep.push_back(e);
            q_.swap(keep);
        }
    }
    size_t pending() const { return q_.size(); }

private:
    static constexpr float kOff = -100.f;
    struct Ev {
        int kind;  // 0 move, 1 down, 2 up
        float x, y;
    };
    static bool finite(float v) { return v - v == 0.f; }
    static float clamp(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }
    void push(int kind, float x, float y) {
        if (q_.size() > kMaxQueue * 4 && kind == 0) return;  // hard bound on a runaway producer
        q_.push_back({kind, x, y});
    }

    float w_, h_;
    FingerId main_ = kNone;
    std::deque<Ev> q_;
};

}  // namespace liq
