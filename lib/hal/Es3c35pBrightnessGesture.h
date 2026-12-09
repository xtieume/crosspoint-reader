#pragma once

#include <algorithm>
#include <cstdlib>

class Es3c35pBrightnessGesture {
 public:
  struct Update {
    bool consumed = false;
    bool save = false;
    int percent = 80;
  };
  bool ownsContact() const { return state == State::Dragging; }

  Update update(bool down, int x, int y, int brightness) {
    Update result{false, false, brightness};
    if (!down) {
      result.consumed = result.save = state == State::Dragging;
      state = State::Idle;
      wasDown = false;
      return result;
    }
    if (!wasDown && x < 48) {
      state = State::Candidate;
      startX = x;
      startY = y;
      startBrightness = brightness;
    }
    wasDown = true;
    const int dy = startY - y;
    switch (state) {
      case State::Idle:
        return result;
      case State::Candidate:
        if (std::abs(x - startX) > 18 && std::abs(x - startX) > std::abs(dy)) {
          state = State::Idle;
          return result;
        }
        result.consumed = true;
        if (std::abs(dy) < 12) return result;
        state = State::Dragging;
        [[fallthrough]];
      case State::Dragging:
        result.consumed = true;
        result.percent = std::clamp(startBrightness + dy * 90 / 300, 10, 100);
        return result;
    }
    return result;
  }

 private:
  enum class State { Idle, Candidate, Dragging };
  State state = State::Idle;
  bool wasDown = false;
  int startX = 0, startY = 0, startBrightness = 80;
};
