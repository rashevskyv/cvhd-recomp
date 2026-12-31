// Host check of the menu-only A/B exchange: g++ -std=c++17 tools/nx_menu_ab_test.cpp -o /tmp/nx_menu_ab_test && /tmp/nx_menu_ab_test
#undef NDEBUG
#include <cassert>

#include "../switch/host/include/rex/nx_menu_ab.h"

int main() {
  assert(NxMenuAction(13, 0x82420000) == 14);  // a menu
  assert(NxMenuAction(14, 0x82420000) == 13);
  assert(NxMenuAction(15, 0x82420000) == 15);  // X, Y: by position everywhere
  assert(NxMenuAction(16, 0x82420000) == 16);
  assert(NxMenuAction(13, 0x823E7C64) == 13);  // Button Config capture
  assert(NxMenuAction(14, 0x82449A3C) == 14);  // configured buttons
  assert(NxMenuAction(13, 0x8259ECA0) == 13);  // the range's first address
  assert(NxMenuAction(13, 0x8259EEB8) == 14);  // and one past its end
  assert(NxMenuAction(13, 0x830A1234) == 13);  // a character DLL
  assert(NxTitleAction(13, 0x82480400) == 14);
  assert(NxTitleAction(13, 0x82445260) == 13);  // the pass-through: already exchanged once
  assert(NxTitleAction(5, 0x82480400) == 5);
}
