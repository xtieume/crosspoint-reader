#pragma once

#include <cstdint>

class Es3c35pBootButton {
 public:
  enum class Action { None, Sleep, Mochi };

  void consumeUntilRelease() { state = State::Consumed; }

  Action update(bool down, uint32_t now) {
    if (down != rawDown) {
      rawDown = down;
      changedAt = now;
    }
    if (now - changedAt < DEBOUNCE_MS) return Action::None;

    switch (state) {
      case State::Consumed:
        if (!down) state = State::Ready;
        break;
      case State::Ready:
        if (down) {
          downAt = changedAt;
          state = State::Held;
        }
        break;
      case State::Held:
        if (!down) {
          state = State::Ready;
          return changedAt - downAt < LONG_PRESS_MS ? Action::Sleep : Action::Mochi;
        }
        if (now - downAt >= LONG_PRESS_MS) {
          state = State::Consumed;
          return Action::Mochi;
        }
        break;
    }
    return Action::None;
  }

 private:
  static constexpr uint32_t DEBOUNCE_MS = 30;
  static constexpr uint32_t LONG_PRESS_MS = 800;
  enum class State { Ready, Held, Consumed };
  // A held BOOT during startup or wake must be released before accepting input.
  State state = State::Consumed;
  bool rawDown = false;
  uint32_t changedAt = 0;
  uint32_t downAt = 0;
};
