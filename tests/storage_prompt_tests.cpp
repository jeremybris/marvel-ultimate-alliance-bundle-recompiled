// Gold Edition's "No storage device selected" prompt: the main menu is sent to the device selector once instead.
// Run: mua_storage_prompt_tests

#include <cstdio>
#include <initializer_list>

#include "storage_prompt.h"

namespace {

int g_failures = 0;
int g_checks = 0;

#define CHECK(cond)                                                 \
  do {                                                              \
    ++g_checks;                                                     \
    if (!(cond)) {                                                  \
      ++g_failures;                                                 \
      std::printf("  FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); \
    }                                                               \
  } while (0)

constexpr int32_t kMenu = 3;

void TestPromptIsReplacedOnce() {
  std::printf("the prompt state becomes the selector state once per pass\n");
  mua::StoragePromptSkip skip;
  CHECK(skip.Next(kMenu, mua::kStorageStateFindProfile, false) == mua::kStorageStateFindProfile);
  CHECK(skip.Next(kMenu, mua::kStorageStatePrompt, false) == mua::kStorageStateSelect);
  CHECK(skip.Next(kMenu, mua::kStorageStateSelect, false) == mua::kStorageStateSelect);
  // The selector failed and the game came back: the prompt opens as the game intends.
  CHECK(skip.Next(kMenu, mua::kStorageStatePrompt, false) == mua::kStorageStatePrompt);
  // A new pass through the menu tries again.
  CHECK(skip.Next(kMenu, mua::kStorageStateFindProfile, false) == mua::kStorageStateFindProfile);
  CHECK(skip.Next(kMenu, mua::kStorageStatePrompt, false) == mua::kStorageStateSelect);
}

void TestOtherStatesAreUntouched() {
  std::printf("a chosen device, the other states and the other menu modes are left alone\n");
  mua::StoragePromptSkip skip;
  CHECK(skip.Next(kMenu, mua::kStorageStatePrompt, true) == mua::kStorageStatePrompt);
  for (int32_t state : {0, 3, 4, 5, 6, 7}) {
    CHECK(skip.Next(kMenu, state, false) == state);
  }
  for (int32_t mode : {0, 1, 2, 7}) {
    CHECK(!mua::StorageMenuModeActive(mode));
    CHECK(skip.Next(mode, mua::kStorageStatePrompt, false) == mua::kStorageStatePrompt);
  }
  for (int32_t mode : {3, 4, 5, 6}) {
    mua::StoragePromptSkip each;
    CHECK(each.Next(mode, mua::kStorageStatePrompt, false) == mua::kStorageStateSelect);
  }
}

}  // namespace

int main() {
  TestPromptIsReplacedOnce();
  TestOtherStatesAreUntouched();
  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures ? 1 : 0;
}
