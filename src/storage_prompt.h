#pragma once

#include <cstdint>

namespace mua {

// Gold Edition's main menu runs a small state machine for the save device (guest sub_82234F50):
//   1: look up the pad's profile          2: no device chosen yet -> the "No storage device selected" prompt
//   3: open the device selector and wait  4: enumerate the saves
// The port has exactly one storage device and the selector returns it at once, so the prompt of state 2 only costs
// a button press on every launch. The first time the menu reaches it, it is sent to state 3 instead, which is what
// the prompt's "Select a device" row does. If the selector then fails, the game returns to state 2 and the prompt
// opens as before.
inline constexpr int32_t kStorageStateFindProfile = 1;
inline constexpr int32_t kStorageStatePrompt = 2;
inline constexpr int32_t kStorageStateSelect = 3;

inline constexpr uint32_t kStorageMenuModeOffset = 4;
inline constexpr uint32_t kStorageStateOffset = 8;
inline constexpr uint32_t kStorageDeviceChosenOffset = 3180;

// The menu modes in which the game runs the state machine at all.
constexpr bool StorageMenuModeActive(int32_t mode) {
  return mode >= 3 && mode <= 6;
}

class StoragePromptSkip {
 public:
  // The state to run this frame, given the state the game is in.
  constexpr int32_t Next(int32_t mode, int32_t state, bool device_chosen) {
    if (!StorageMenuModeActive(mode)) {
      return state;
    }
    if (state == kStorageStateFindProfile) {
      tried_ = false;  // a new pass through the menu
      return state;
    }
    if (state == kStorageStatePrompt && !device_chosen && !tried_) {
      tried_ = true;
      return kStorageStateSelect;
    }
    return state;
  }

 private:
  bool tried_ = false;
};

}  // namespace mua
