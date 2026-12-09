#pragma once

#include <stddef.h>
#include <stdint.h>

// Single-contact gestures in LCD pixels; the renderer consumes 800x480 framebuffer coordinates.
class Es3c35pTouch {
 public:
  struct Point { uint16_t x = 0; uint16_t y = 0; };

  static bool parse(const uint8_t* packet, size_t size, Point& point) {
    for (size_t i = 0; i + 7 <= size; i += 7) {
      if (!(packet[i] & 0x80)) continue;
      const unsigned x = ((packet[i] & 0x3F) << 8) | packet[i + 1];
      const unsigned y = ((packet[i + 2] & 0x3F) << 8) | packet[i + 3];
      point = {static_cast<uint16_t>(x < 320 ? x : 319), static_cast<uint16_t>(y < 480 ? y : 479)};
      return true;
    }
    return false;
  }

  static void normalize(Point point, float& nx, float& ny) {
    // Inverse of HalDisplay's fixed portrait scaling, before GfxRenderer applies its orientation.
    nx = (point.y * 800 / 480 + 0.5f) / 800;
    ny = (479 - point.x * 480 / 320 + 0.5f) / 480;
  }

  void update(bool pressed, Point point, uint32_t now) {
    pressEdge = releaseEdge = longEdge = false;
    if (!down) suppressed = false;
    if (pressed) {
      releasePending = false;
      if (!down) {
        start = point;
        downAt = now;
        pressEdge = true;
        moved = dragged = longFired = false;
      }
      last = point;
      const int dx = distance(last.x, start.x), dy = distance(last.y, start.y);
      moved |= dx > 18 || dy > 18;
      dragged |= dx >= 40 || dy >= 40;
      if (!moved && !suppressed && !longFired && now - downAt >= 500) {
        longEdge = longFired = true;
      }
      down = true;
    } else if (down) {
      /* Release debounce (35ms): ignore brief lift-off / contact bounce frames on ST77922 TDDI */
      if (!releasePending) {
        releasePending = true;
        releaseStartAt = now;
      } else if (now - releaseStartAt >= 35) {
        releasePending = false;
        down = false;
        heldMs = releaseStartAt - downAt;
        /* Post-tap cooldown (160ms) at same spot prevents duplicate keystrokes (e.g. '1' -> '11') */
        const bool isTapCandidate = !suppressed && !dragged && !longFired;
        if (isTapCandidate && hasLastTap && (now - lastTapAt) < 160 &&
            distance(start.x, lastTapPt.x) < 28 && distance(start.y, lastTapPt.y) < 28) {
          suppressed = true;
        } else {
          releaseEdge = true;
          if (isTapCandidate) {
            hasLastTap = true;
            lastTapAt = now;
            lastTapPt = start;
          }
        }
      }
    }
  }

  bool isPressed() const { return down; }
  Point position() const { return last; }
  bool released() const { return releaseEdge; }
  bool activity() const { return down || releaseEdge; }
  uint32_t duration() const { return heldMs; }
  void suppress() { if (down || releaseEdge) suppressed = true; }

  bool tap(float& nx, float& ny) const {
    if (!releaseEdge || suppressed || dragged || longFired) return false;
    normalize(start, nx, ny);
    return true;
  }
  bool pressedAt(float& nx, float& ny) const {
    if (!pressEdge || suppressed) return false;
    normalize(start, nx, ny);
    return true;
  }
  bool candidate(float& nx, float& ny, unsigned long& elapsed, uint32_t now) const {
    if (!down || suppressed || moved) return false;
    elapsed = now - downAt;
    normalize(start, nx, ny);
    return true;
  }
  bool held(float& nx, float& ny) const {
    if (!down || suppressed) return false;
    normalize(last, nx, ny);
    return true;
  }
  bool longPress(float& nx, float& ny) const {
    if (!longEdge || suppressed) return false;
    normalize(start, nx, ny);
    return true;
  }
  bool swipe(float& sx, float& sy, float& ex, float& ey) const {
    if (!releaseEdge || suppressed || heldMs > 700) return false;
    if (distance(last.x, start.x) < 40 && distance(last.y, start.y) < 40) return false;
    normalize(start, sx, sy);
    normalize(last, ex, ey);
    return true;
  }

 private:
  static int distance(int a, int b) { return a > b ? a - b : b - a; }
  Point start{}, last{}, lastTapPt{};
  uint32_t downAt = 0, heldMs = 0, releaseStartAt = 0, lastTapAt = 0;
  bool down = false, releasePending = false, hasLastTap = false;
  bool pressEdge = false, releaseEdge = false, longEdge = false;
  bool suppressed = false, moved = false, dragged = false, longFired = false;
};
