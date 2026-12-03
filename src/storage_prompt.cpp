// Gold Edition: chooses the port's one storage device without the main menu's "No storage device selected" prompt.

#include "storage_prompt.h"

#if defined(MUA_RUNTIME_MUA1_GOLD)

#include <bit>
#include <cstdint>
#include <cstring>

#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/ppc.h>

#include "guest_map.h"

// The main menu's save device state machine.
#define MUA_GOLD_STORAGE_STATE_MACHINE sub_82234F50

namespace {

mua::StoragePromptSkip g_storage_prompt;

int32_t LoadGuestInt(const uint8_t* base, uint32_t address) {
  uint32_t value = 0;
  std::memcpy(&value, base + address, sizeof(value));
  return int32_t(std::byteswap(value));
}

void StoreGuestInt(uint8_t* base, uint32_t address, int32_t value) {
  const uint32_t swapped = std::byteswap(uint32_t(value));
  std::memcpy(base + address, &swapped, sizeof(swapped));
}

}  // namespace

REX_EXTERN(MUA_GUEST_ORIGINAL(MUA_GOLD_STORAGE_STATE_MACHINE));
REX_HOOK_RAW(MUA_GOLD_STORAGE_STATE_MACHINE) {
  const uint32_t self = ctx.r3.u32;
  const int32_t state = LoadGuestInt(base, self + mua::kStorageStateOffset);
  const int32_t next = g_storage_prompt.Next(LoadGuestInt(base, self + mua::kStorageMenuModeOffset), state,
                                             base[self + mua::kStorageDeviceChosenOffset] != 0);
  if (next != state) {
    StoreGuestInt(base, self + mua::kStorageStateOffset, next);
    REXLOG_INFO("Storage device: selected without the main menu prompt");
  }
  MUA_GUEST_ORIGINAL(MUA_GOLD_STORAGE_STATE_MACHINE)(ctx, base);
}

#endif
