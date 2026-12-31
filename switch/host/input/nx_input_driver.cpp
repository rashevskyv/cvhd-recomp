#include <rex/input/nx/nx_input_driver.h>

#include <atomic>
#include <cstdio>
#include <ctime>
#include <unistd.h>
#include <cstdlib>
#include <cstring>

#include <rex/input/flags.h>
#include <rex/logging.h>
#include <rex/nx_bench.h>
#include <rex/nx_menu.h>
#include <rex/nx_trace.h>

extern "C" void rex_nx_quick_exit(const char* why);  // switch_nx.cpp: ends the process
extern "C" volatile unsigned rex_nx_swaps;           // switch_nx.cpp: frames presented
extern "C" void rex_nx_bench_guest(NxBenchGuest* out);  // src/guest_hooks.cpp

namespace rex::input::nx {

namespace {

constexpr DeviceId kPad = static_cast<DeviceId>(0x4E580000);  // "NX"

// Every button by position, as on the Xbox pad: Switch B (bottom) = A, A (right) = B, Y (left) = X, X (top) = Y. The
// menus read A and B exchanged (src/guest_hooks.cpp, nx_menu.cpp), so there Switch A confirms and B cancels.
struct ButtonMap {
  uint64_t nx;
  uint16_t x360;
};
constexpr ButtonMap kButtons[] = {
    {HidNpadButton_B, X_INPUT_GAMEPAD_A},
    {HidNpadButton_A, X_INPUT_GAMEPAD_B},
    {HidNpadButton_Y, X_INPUT_GAMEPAD_X},
    {HidNpadButton_X, X_INPUT_GAMEPAD_Y},
    {HidNpadButton_Plus, X_INPUT_GAMEPAD_START},
    {HidNpadButton_Minus, X_INPUT_GAMEPAD_BACK},
    {HidNpadButton_L, X_INPUT_GAMEPAD_LEFT_SHOULDER},
    {HidNpadButton_R, X_INPUT_GAMEPAD_RIGHT_SHOULDER},
    {HidNpadButton_StickL, X_INPUT_GAMEPAD_LEFT_THUMB},
    {HidNpadButton_StickR, X_INPUT_GAMEPAD_RIGHT_THUMB},
    {HidNpadButton_Up, X_INPUT_GAMEPAD_DPAD_UP},
    {HidNpadButton_Down, X_INPUT_GAMEPAD_DPAD_DOWN},
    {HidNpadButton_Left, X_INPUT_GAMEPAD_DPAD_LEFT},
    {HidNpadButton_Right, X_INPUT_GAMEPAD_DPAD_RIGHT},
};

// The bench run: sdmc:/switch/cvhd/bench, "<seconds> <stage> <stage> ..." with the stages' file numbers, for example
// "90 0 1 2 5 7 8". The pad plays by itself: through the menus by the page shown, then in the stage (src/guest_hooks.cpp
// forces the first stage of the list), logs the frame times and leaves. The file is consumed at start; the run writes
// back the other stages at its end (not after a crash) for the next start, which takes them only within 15 minutes. The
// real pad and pad.txt are off. The run plays on a copy of the save (windowed_app_main_nx.cpp).
constexpr const char* kBenchPath = "sdmc:/switch/cvhd/bench";
constexpr uint64_t kWarmupMs = 10000;  // the stage's intro: not counted
constexpr uint64_t kHungMs = 180000;   // no pad poll for so long: the game hangs

struct Bench {
  bool on = false;
  NxBenchRequest request;
  uint64_t start_ms = 0, loaded_ms = 0, entered_ms = 0;
  // the menus
  NxBenchGuest seen;
  uint64_t seen_ms = 0, press_ms = 0;
  NxBenchKey key = NxBenchKey::None;
  int downs = 0;
  bool view_down = false;  // word "zoom": the right stick is held
  // the frames, written by the sampler thread while `measure` is set, read after it ended
  Thread sampler;
  bool sampling = false;
  std::atomic<bool> stop{false}, measure{false};
  std::atomic<uint64_t> polled_ms{0};  // the last pad poll
  uint32_t frames = 0, le17 = 0, le34 = 0, longest_us = 0;
  uint64_t total_us = 0;
};
Bench g_bench;

uint64_t NowMs() { return armTicksToNs(armGetSystemTick()) / 1000000ull; }

// The other stages of the list go back into the file for the next start.
void BenchWriteRest() {
  char rest[128];
  if (!NxBenchRest(g_bench.request, (long long)std::time(nullptr), rest, sizeof(rest))) return;
  if (FILE* fp = std::fopen(kBenchPath, "w")) {
    std::fprintf(fp, "%s\n", rest);
    std::fclose(fp);
    std::printf("[nx] bench: next start runs \"%s\"\n", rest);
  }
}

// Watches the swap counter every 0.5 ms: the pad is polled once a frame only, too coarse to time a frame. Also ends a
// game that hangs: every other time limit is checked at a pad poll.
void BenchSample(void*) {
  unsigned last = rex_nx_swaps;
  uint64_t tick = 0;
  while (!g_bench.stop) {
    svcSleepThread(g_bench.measure ? 500000 : 5000000);
    if (NowMs() > g_bench.polled_ms + kHungMs) {
      std::printf("[nx] bench: HUNG, stage %d: no pad poll for %llu s\n", g_bench.request.stages[0],
                  (unsigned long long)(kHungMs / 1000));
      BenchWriteRest();
      std::fflush(stdout);
      rex_nx_quick_exit("the bench hangs");
      return;
    }
    const unsigned swaps = rex_nx_swaps;
    if (!g_bench.measure) tick = 0;
    if (swaps == last) continue;
    const uint64_t now = armGetSystemTick();
    if (g_bench.measure && tick) {
      const uint32_t us = uint32_t(armTicksToNs(now - tick) / 1000 / (swaps - last));
      for (unsigned i = last; i != swaps; i++) {
        g_bench.frames++;
        g_bench.total_us += us;
        g_bench.le17 += us < 17500;  // "17" and "34" with the sampler's 0.5 ms
        g_bench.le34 += us < 34500;
      }
      if (us > g_bench.longest_us) g_bench.longest_us = us;
    }
    if (g_bench.measure) tick = now;
    last = swaps;
  }
}

void BenchLoad() {
  FILE* fp = std::fopen(kBenchPath, "r");
  if (!fp) return;
  char line[128] = "";
  const bool read = std::fgets(line, sizeof(line), fp) != nullptr;
  std::fclose(fp);
  unlink(kBenchPath);  // consumed now: after a crash or a hang the next start plays as always
  if (!read || !NxBenchParse(line, g_bench.request)) {
    std::printf("[nx] bench: off, the file is not \"<seconds> <stage 0 1 2 5 7 8> ...\": %s\n", line);
    return;
  }
  const long long age = g_bench.request.written ? (long long)std::time(nullptr) - g_bench.request.written : 0;
  if (age > 900 || age < -60) {
    std::printf("[nx] bench: off, the rest of an old run (%lld s)\n", age);
    return;
  }
  g_bench.on = true;
  rex_nx_ab_lateflip = g_bench.request.lateflip;
  rex_nx_ab_yield0 = g_bench.request.yield0;
  g_bench.start_ms = NowMs();
  g_bench.polled_ms = g_bench.start_ms;
  g_bench.sampling = R_SUCCEEDED(threadCreate(&g_bench.sampler, BenchSample, nullptr, nullptr, 0x10000, 0x2C, -2)) &&
                     R_SUCCEEDED(threadStart(&g_bench.sampler));
  std::printf("[nx] bench: on, stage %d for %u s, %d stage(s) in the list, sampler %s, lateflip %d, yield0 %d, roam %d, zoom %d\n",
              g_bench.request.stages[0], g_bench.request.seconds, g_bench.request.count,
              g_bench.sampling ? "on" : "FAILED", rex_nx_ab_lateflip, rex_nx_ab_yield0, g_bench.request.roam,
              g_bench.request.zoom);
  std::fflush(stdout);
}

// Ends the process by the settings menu's EXIT GAME way (switch_nx.cpp). ran: the stage was measured. The other stages go
// back into the file either way: one stage that is not reached does not end the list. ponytail: the game does not start
// itself again (this exit ends the process, so envSetNextLoad would do nothing); the launcher starts it once per stage.
void BenchEnd(bool ran) {
  g_bench.on = false;
  g_bench.measure = false;
  g_bench.stop = true;
  if (g_bench.sampling) {
    threadWaitForExit(&g_bench.sampler);
    threadClose(&g_bench.sampler);
  }
  const int stage = g_bench.request.stages[0];
  if (ran) {
    const double s = g_bench.total_us / 1e6;
    const uint32_t n = g_bench.frames ? g_bench.frames : 1;
    std::printf("[nx] bench: stage %d done: fps mean %.1f, <=17 ms %.1f%%, <=34 ms %.1f%%, longest %u ms, %u frames in %.1f s\n",
                stage, s > 0 ? g_bench.frames / s : 0.0, 100.0 * g_bench.le17 / n, 100.0 * g_bench.le34 / n,
                g_bench.longest_us / 1000, g_bench.frames, s);
  }
  char trace[64];
  std::snprintf(trace, sizeof(trace), "sdmc:/switch/cvhd/frame_chain_%d.bin", stage);
  rex_nx_trace_write(trace);
  BenchWriteRest();
  std::fflush(stdout);
  rex_nx_quick_exit("the bench is over");
}

// The 360 buttons and the left stick's x for this moment (called at every pad poll).
uint16_t BenchPad(int16_t* lx) {
  const uint64_t now = NowMs();
  g_bench.polled_ms = now;
  NxBenchGuest g;
  rex_nx_bench_guest(&g);
  const int stage = g_bench.request.stages[0];
  const bool loaded = g.load == 3 && g.index == NxBenchIndex(stage);
  if (!loaded) g_bench.loaded_ms = 0;
  else if (!g_bench.loaded_ms) g_bench.loaded_ms = now;
  // Word "entry": record the entry's frames, from the state before play (only the first arm counts).
  if (g_bench.request.entry && !g_bench.entered_ms && loaded && g.scene >= 10) rex_nx_trace_arm(200);
  // In play: the scene says so; a minute after the load it counts without that (the scene's state is read, not tested).
  if (!g_bench.entered_ms && loaded && (g.scene == 11 || now - g_bench.loaded_ms > 60000)) {
    g_bench.entered_ms = now;
    std::printf("[nx] bench: stage %d entered (index %d, id %d, scene %d) after %llu s\n", stage, g.index, g.id, g.scene,
                (unsigned long long)((now - g_bench.start_ms) / 1000));
    std::fflush(stdout);
  }

  if (g_bench.entered_ms) {
    const uint64_t in = now - g_bench.entered_ms;
    // Died, cleared or thrown out. 12 lasts one tick at most (the scene can enter and leave it in the same one), then come
    // the higher states of the result screens, which must not count as play.
    const bool over = g.scene >= 12 || g.load != 3;
    if (over || in > kWarmupMs + g_bench.request.seconds * 1000ull) {
      if (over) std::printf("[nx] bench: the stage ended early after %llu s (scene %d, load %d)\n",
                            (unsigned long long)(in / 1000), g.scene, g.load);
      BenchEnd(true);
      return 0;
    }
    g_bench.measure = in > kWarmupMs;
    if (in > kWarmupMs + g_bench.request.seconds * 500ull) rex_nx_trace_arm(200);  // once, mid-run
    const uint16_t view = g_bench.request.zoom && NxBenchZoomPress(in) ? X_INPUT_GAMEPAD_RIGHT_THUMB : 0;
    // The totals so far: the difference of two such lines (and of the done line) is one view's numbers. The sampler
    // thread writes them meanwhile; a count off by a frame does not matter here.
    if (view && !g_bench.view_down)
      std::printf("[nx] bench: next camera view at %llu s, so far %u frames, %u in 17 ms, %u in 34 ms, %.1f s\n",
                  (unsigned long long)(in / 1000), g_bench.frames, g_bench.le17, g_bench.le34, g_bench.total_us / 1e6);
    g_bench.view_down = view != 0;
    if (g_bench.request.roam) {
      const NxBenchMove m = NxBenchRoam(in, stage);
      *lx = int16_t(m.dir * 32767);
      return view | (m.dir < 0 ? X_INPUT_GAMEPAD_DPAD_LEFT : m.dir > 0 ? X_INPUT_GAMEPAD_DPAD_RIGHT : 0) |
             (m.jump ? X_INPUT_GAMEPAD_A : 0) | (m.blow ? X_INPUT_GAMEPAD_X : 0);
    }
    // Every 6 s: a walk of 2.5 s with a jump (two to the right, one back), then blows; blows on the walk too.
    const uint64_t t = in % 6000;
    const uint16_t blow = view | ((in / 150) % 2 ? X_INPUT_GAMEPAD_X : 0);
    if (t >= 2500) return blow;
    const bool back = (in / 6000) % 3 == 2;
    *lx = back ? -32767 : 32767;  // the stick and the d-pad: the navigation notes walk with the d-pad
    return blow | (back ? X_INPUT_GAMEPAD_DPAD_LEFT : X_INPUT_GAMEPAD_DPAD_RIGHT) | (t >= 300 && t < 600 ? X_INPUT_GAMEPAD_A : 0);
  }

  if (now - g_bench.start_ms > 300000) {
    std::printf("[nx] bench: GAVE UP, stage %d not entered in 300 s: page %d state %d row %d load %d index %d scene %d\n",
                stage, g.page, g.state, g.row, g.load, g.index, g.scene);
    BenchEnd(false);
    return 0;
  }
  if (g.page != g_bench.seen.page || g.state != g_bench.seen.state || g.row != g_bench.seen.row) {
    if (g.page != g_bench.seen.page) g_bench.downs = 0;
    g_bench.seen = g;
    g_bench.seen_ms = now;
  }
  // A = confirm, B = cancel: the guest's menus read the two exchanged.
  const uint16_t bit = g_bench.key == NxBenchKey::Start ? X_INPUT_GAMEPAD_START
                       : g_bench.key == NxBenchKey::A   ? X_INPUT_GAMEPAD_B
                       : g_bench.key == NxBenchKey::B   ? X_INPUT_GAMEPAD_A
                       : g_bench.key == NxBenchKey::Up  ? X_INPUT_GAMEPAD_DPAD_UP
                       : g_bench.key == NxBenchKey::Down ? X_INPUT_GAMEPAD_DPAD_DOWN
                                                        : 0;
  if (g.starting) return 0;  // loading: a START there could pause the stage
  if (g_bench.press_ms && now - g_bench.press_ms < 400) return bit;  // held: a short press is missed at a low fps
  // Next press: the screen has stood still for 1 s and takes input, and the last press is 2 s old. A screen with no
  // page (the title) gets START.
  if ((g.load == 3 && g.index >= 0) || now - g_bench.seen_ms < 1000 || (g_bench.press_ms && now - g_bench.press_ms < 2000) ||
      (g.page >= 0 && g.state != 5 && now - g_bench.seen_ms < 10000))  // 10 s: in case the state says less than the screen
    return 0;
  g_bench.key = NxBenchMenu(g.page, g.row, g_bench.downs);
  if (g_bench.key == NxBenchKey::None) return 0;
  if (g_bench.key == NxBenchKey::Down || g_bench.key == NxBenchKey::Up) g_bench.downs++;
  g_bench.press_ms = now;
  std::printf("[nx] bench: page %d row %d: press %d (%llu s)\n", g.page, g.row, int(g_bench.key),
              (unsigned long long)((now - g_bench.start_ms) / 1000));
  std::fflush(stdout);
  return 0;  // down from the next poll
}

int16_t ClampStick(int32_t v) {
  if (v > 32767) v = 32767;
  if (v < -32767) v = -32767;
  return static_cast<int16_t>(v);
}

}  // namespace

NXInputDriver::NXInputDriver(rex::ui::Window* window, size_t window_z_order)
    : InputDriver(window, window_z_order) {}

NXInputDriver::~NXInputDriver() = default;

X_STATUS NXInputDriver::Setup() {
  padConfigureInput(1, HidNpadStyleSet_NpadStandard);
  padInitializeDefault(&pad_);
  rumble_enabled_ = access("sdmc:/switch/cvhd/norumble", F_OK) != 0;
  vib_ok_[0] = R_SUCCEEDED(hidInitializeVibrationDevices(vib_[0], 2, HidNpadIdType_Handheld, HidNpadStyleTag_NpadHandheld));
  // ponytail: the No1 handles are made for the style present at start (Pro Controller or a Joy-Con pair);
  // a controller swapped later keeps the handheld set or none until the next start.
  const u32 style1 = hidGetNpadStyleSet(HidNpadIdType_No1);
  vib_ok_[1] = R_SUCCEEDED(hidInitializeVibrationDevices(vib_[1], 2, HidNpadIdType_No1,
                                                          (style1 & HidNpadStyleTag_NpadFullKey) ? HidNpadStyleTag_NpadFullKey : HidNpadStyleTag_NpadJoyDual));
  REXLOG_INFO("[nx] input: libnx pad (handheld / Joy-Con pair / Pro Controller) as gamepad 0; rumble {} (handheld {}, No1 {})",
              rumble_enabled_ ? "on" : "off (norumble)", vib_ok_[0] ? "ok" : "no", vib_ok_[1] ? "ok" : "no");
  return X_STATUS_SUCCESS;
}

void NXInputDriver::EnumerateDevices(std::vector<DeviceInfo>& out) {
  DeviceInfo info;
  info.id = kPad;
  info.name = "Switch pad";
  info.synthetic = false;
  out.push_back(info);
}

X_RESULT NXInputDriver::GetDeviceCapabilities(DeviceId id, uint32_t flags, X_INPUT_CAPABILITIES* out_caps) {
  (void)flags;
  if (id != kPad) {
    return X_ERROR_DEVICE_NOT_CONNECTED;
  }
  if (out_caps) {
    std::memset(out_caps, 0, sizeof(*out_caps));
    out_caps->type = 0x01;      // XINPUT_DEVTYPE_GAMEPAD
    out_caps->sub_type = 0x01;  // XINPUT_DEVSUBTYPE_GAMEPAD
    out_caps->gamepad.buttons = 0xFFFF;
    out_caps->gamepad.left_trigger = 0xFF;
    out_caps->gamepad.right_trigger = 0xFF;
    out_caps->gamepad.thumb_lx = static_cast<int16_t>(0x7FFF);
    out_caps->gamepad.thumb_ly = static_cast<int16_t>(0x7FFF);
    out_caps->gamepad.thumb_rx = static_cast<int16_t>(0x7FFF);
    out_caps->gamepad.thumb_ry = static_cast<int16_t>(0x7FFF);
    out_caps->vibration.left_motor_speed = 0xFFFF;
    out_caps->vibration.right_motor_speed = 0xFFFF;
  }
  return X_ERROR_SUCCESS;
}

// Scheduled presses from sdmc:/switch/cvhd/pad.txt, one per line: "<seconds>:<BUTTON>[+BUTTON][:<hold ms>]"
// (START BACK A B X Y LB RB LT RT UP DOWN LEFT RIGHT LS RS, the sticks LSUP LSDOWN LSLEFT LSRIGHT RSUP
// RSDOWN RSLEFT RSRIGHT; the hold defaults to 200 ms; the names are the 360's, so in menus B confirms), seconds
// from the driver's start. Test automation in Eden and on the console: the keyboard in Eden needs
// focus, this does not. A "#" starts a comment.
void NXInputDriver::LoadSchedule() {
  schedule_loaded_ = true;
  t0_tick_ = armGetSystemTick();
  FILE* fp = std::fopen("sdmc:/switch/cvhd/pad.txt", "r");
  if (!fp) return;
  struct Name {
    const char* name;
    uint16_t bit;
  };
  static const Name names[] = {{"START", X_INPUT_GAMEPAD_START}, {"BACK", X_INPUT_GAMEPAD_BACK},
                               {"A", X_INPUT_GAMEPAD_A},         {"B", X_INPUT_GAMEPAD_B},
                               {"X", X_INPUT_GAMEPAD_X},         {"Y", X_INPUT_GAMEPAD_Y},
                               {"LB", X_INPUT_GAMEPAD_LEFT_SHOULDER}, {"RB", X_INPUT_GAMEPAD_RIGHT_SHOULDER},
                               {"UP", X_INPUT_GAMEPAD_DPAD_UP},  {"DOWN", X_INPUT_GAMEPAD_DPAD_DOWN},
                               {"LEFT", X_INPUT_GAMEPAD_DPAD_LEFT}, {"RIGHT", X_INPUT_GAMEPAD_DPAD_RIGHT},
                               {"LS", X_INPUT_GAMEPAD_LEFT_THUMB}, {"RS", X_INPUT_GAMEPAD_RIGHT_THUMB}};
  char line[128];
  while (std::fgets(line, sizeof(line), fp)) {
    if (line[0] == '#' || line[0] == '\n') continue;
    char* p = line;
    double seconds = std::strtod(p, &p);
    if (*p != ':') continue;
    p++;
    Scheduled s{};
    s.start_tick = t0_tick_ + armNsToTicks(uint64_t(seconds * 1e9));
    uint32_t hold_ms = 200;
    char* buttons = p;
    char* colon = std::strchr(p, ':');
    if (colon) {
      *colon = 0;
      hold_ms = uint32_t(std::strtoul(colon + 1, nullptr, 10));
    }
    for (char* tok = std::strtok(buttons, "+ \r\n"); tok; tok = std::strtok(nullptr, "+ \r\n")) {
      for (const Name& n : names) {
        if (std::strcmp(tok, n.name) == 0) s.buttons |= n.bit;
      }
      if (std::strcmp(tok, "LT") == 0) s.left_trigger = true;
      if (std::strcmp(tok, "RT") == 0) s.right_trigger = true;
      if (std::strcmp(tok, "LSUP") == 0) s.ly = 32767;
      if (std::strcmp(tok, "LSDOWN") == 0) s.ly = -32767;
      if (std::strcmp(tok, "LSLEFT") == 0) s.lx = -32767;
      if (std::strcmp(tok, "LSRIGHT") == 0) s.lx = 32767;
      if (std::strcmp(tok, "RSUP") == 0) s.ry = 32767;
      if (std::strcmp(tok, "RSDOWN") == 0) s.ry = -32767;
      if (std::strcmp(tok, "RSLEFT") == 0) s.rx = -32767;
      if (std::strcmp(tok, "RSRIGHT") == 0) s.rx = 32767;
    }
    s.end_tick = s.start_tick + armNsToTicks(uint64_t(hold_ms) * 1000000ull);
    schedule_.push_back(s);
  }
  std::fclose(fp);
  std::printf("[nx] pad: %zu scheduled presses from pad.txt\n", schedule_.size());
  std::fflush(stdout);
}

X_RESULT NXInputDriver::GetDeviceState(DeviceId id, X_INPUT_STATE* out_state) {
  if (id != kPad) {
    return X_ERROR_DEVICE_NOT_CONNECTED;
  }
  if (!schedule_loaded_) LoadSchedule();
  padUpdate(&pad_);
  // How often the game polls the pad (every poll reads libnx's current HID state: no queue, no extra
  // latency on this side): "[nx] pad: N polls/s" once a second.
  {
    static uint64_t window_start = 0;
    static uint32_t polls = 0;
    const uint64_t now = armGetSystemTick();
    polls++;
    if (!window_start) window_start = now;
    if (now - window_start >= armNsToTicks(1000000000ull)) {
      std::printf("[nx] pad: %u polls/s\n", polls);
      window_start = now;
      polls = 0;
    }
  }
  uint64_t held = padGetButtons(&pad_);
  uint16_t scheduled = 0;
  bool scheduled_lt = false, scheduled_rt = false;
  int16_t slx = 0, sly = 0, srx = 0, sry = 0;
  int16_t bench_lx = 0;
  if (g_bench.on) {  // the bench plays alone
    scheduled = BenchPad(&bench_lx);
    held = uint64_t(scheduled) << 40 | uint64_t(bench_lx > 0) << 60 | uint64_t(bench_lx < 0) << 61;  // every change: a new packet
    slx = bench_lx;
  } else if (!schedule_.empty()) {
    const uint64_t now = armGetSystemTick();
    for (Scheduled& s : schedule_) {
      if (now >= s.start_tick && now < s.end_tick) {
        scheduled |= s.buttons;
        scheduled_lt |= s.left_trigger;
        scheduled_rt |= s.right_trigger;
        if (s.lx) slx = s.lx;
        if (s.ly) sly = s.ly;
        if (s.rx) srx = s.rx;
        if (s.ry) sry = s.ry;
        if (!s.logged) {
          s.logged = true;
          std::printf("[nx] pad: scheduled press buttons 0x%04X at %llu s\n", s.buttons,
                      (unsigned long long)(armTicksToNs(now - t0_tick_) / 1000000000ull));
          std::fflush(stdout);
        }
      }
    }
    if (scheduled || scheduled_lt || scheduled_rt || slx || sly || srx || sry) held ^= 0x8000000000000000ull;  // a change: a new packet
  }
  const HidAnalogStickState left = g_bench.on ? HidAnalogStickState{} : padGetStickPos(&pad_, 0);
  const HidAnalogStickState right = g_bench.on ? HidAnalogStickState{} : padGetStickPos(&pad_, 1);
  if (out_state) {
    std::memset(out_state, 0, sizeof(*out_state));
    uint16_t buttons = 0;
    for (const ButtonMap& m : kButtons) {
      if (held & m.nx) buttons |= m.x360;
    }
    out_state->gamepad.buttons = buttons | scheduled;
    out_state->gamepad.left_trigger = (held & HidNpadButton_ZL) || scheduled_lt ? 0xFF : 0;
    out_state->gamepad.right_trigger = (held & HidNpadButton_ZR) || scheduled_rt ? 0xFF : 0;
    out_state->gamepad.thumb_lx = slx ? slx : ClampStick(left.x);
    out_state->gamepad.thumb_ly = sly ? sly : ClampStick(left.y);
    out_state->gamepad.thumb_rx = srx ? srx : ClampStick(right.x);
    out_state->gamepad.thumb_ry = sry ? sry : ClampStick(right.y);
    if (held != last_buttons_) {
      packet_number_++;
      last_buttons_ = held;
    }
    out_state->packet_number = packet_number_;
    // The settings menu (nx_menu.cpp): minus opens it; while it is open the game sees an idle pad.
    if (rex_nx_menu_input(out_state->gamepad.buttons, out_state->gamepad.thumb_lx, out_state->gamepad.thumb_ly)) {
      std::memset(&out_state->gamepad, 0, sizeof(out_state->gamepad));
    }
  }
  return X_ERROR_SUCCESS;
}

X_RESULT NXInputDriver::SetDeviceVibration(DeviceId id, X_INPUT_VIBRATION* vibration) {
  if (id != kPad) return X_ERROR_DEVICE_NOT_CONNECTED;
  if (!vibration || !rumble_enabled_ || !rex_nx_setting_rumble()) return X_ERROR_SUCCESS;
  const uint16_t left = vibration->left_motor_speed, right = vibration->right_motor_speed;
  // The 360's left motor is the heavy low-frequency one, the right the light high-frequency one; the
  // Switch's actuators take an amplitude per frequency band. Both Joy-Cons get the same values.
  HidVibrationValue v{};
  v.amp_low = left / 65535.0f;
  v.freq_low = 160.0f;
  v.amp_high = right / 65535.0f;
  v.freq_high = 320.0f;
  HidVibrationValue values[2] = {v, v};
  const int set = padIsHandheld(&pad_) ? 0 : 1;
  if (vib_ok_[set]) hidSendVibrationValues(vib_[set], values, 2);
  if (++rumble_calls_ <= 5 || rumble_calls_ % 500 == 0) {
    std::printf("[nx] rumble #%u: left %u right %u (%s)\n", rumble_calls_, left, right, set ? "No1" : "handheld");
    std::fflush(stdout);
  }
  return X_ERROR_SUCCESS;
}

X_RESULT NXInputDriver::GetDeviceKeystroke(DeviceId id, uint32_t flags, X_INPUT_KEYSTROKE* out_keystroke) {
  (void)flags;
  (void)out_keystroke;
  return id == kPad ? X_ERROR_EMPTY : X_ERROR_DEVICE_NOT_CONNECTED;
}

}  // namespace rex::input::nx

// windowed_app_main_nx.cpp, first thing in main (a crash in the boot must not leave the file): true = a bench run.
extern "C" bool rex_nx_bench_load(void) {
  rex::input::nx::BenchLoad();
  return rex::input::nx::g_bench.on;
}

// src/guest_hooks.cpp, src/cvhd_app.h: the stage table index the bench wants, -1 = no bench.
extern "C" int rex_nx_bench_index(void) {
  using rex::input::nx::g_bench;
  return g_bench.on ? NxBenchIndex(g_bench.request.stages[0]) : -1;
}
