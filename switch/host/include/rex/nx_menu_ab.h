// The game reads a button by an action id: 13 = the 360's A, 14 = its B. The pad maps every button by position
// (nx_input_driver.cpp), so Switch A, on the right, is the 360's B. The menus read the two exchanged: Switch A
// confirms, B cancels. Gameplay keeps the positions.
#pragma once
#include <cstdint>

// lr: the guest return address of the caller of the query (title update exe 0.0.2.4; skip_lr would leave it unset).
// These callers read gameplay buttons from the player's config, or capture them for it: they keep the pad's own bits.
inline uint32_t NxMenuAction(uint32_t action, uint32_t lr) {
  constexpr uint32_t raw[][2] = {
      {0x823E7C60, 0x823E7E38},  // Button Config capture
      {0x824495E8, 0x82449A40},  // the player's configured buttons
      {0x8244F2D8, 0x8244F410},  // the same
      {0x8259ECA0, 0x8259EEB8},  // the action dispatcher
  };
  // 0x83000000 and up is a DLL module: characters, shots, enemies. All gameplay.
  if ((action != 13 && action != 14) || lr >= 0x83000000) return action;
  for (const auto& r : raw)
    if (lr >= r[0] && lr < r[1]) return action;
  return 27 - action;
}

// The lower query (sub_825C3F18) has one menu caller of its own: the title screen. All its other A/B reads come
// through the query above, already exchanged.
inline uint32_t NxTitleAction(uint32_t action, uint32_t lr) {
  return lr >= 0x824802F8 && lr < 0x82480F70 && (action == 13 || action == 14) ? 27 - action : action;
}
