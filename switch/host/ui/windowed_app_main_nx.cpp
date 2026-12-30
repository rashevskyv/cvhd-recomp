// main() for the Switch build: the SDK's windowed_app_main_sdl.cpp without SDL. The game data and
// user data live in sdmc:/switch/cvhd/.
#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <cstdlib>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include <unistd.h>

#include <switch.h>

#include <rex/cvar.h>
#include <rex/logging.h>
#include <rex/ui/window_nx.h>
#include <rex/ui/windowed_app.h>

#ifdef __SWITCH2__
extern "C" void rex_nx2_end_title(void);  // switch2/host/nx2_exit.cpp
#endif

namespace {
// Step marks in sdmc:/switch/cvhd/cvhd_log.txt (stdout), flushed at once: a crash names the step.
void step(const char* what) {
  std::printf("[nx] %s\n", what);
  std::fflush(stdout);
}

// The bench run's user folder with a fresh copy of the player's save, so the run cannot touch the save. No save yet: the
// game makes its own there. The DLC stays out (the bench plays the six stages of the game itself).
constexpr const char* kBenchUser = "sdmc:/switch/cvhd/bench_user";
void bench_copy_save() {
  for (const char* file : {"/B13EBABEBABEBABE/58410A7A/00000001/dchd_savedata/savedata.dat",
                           "/B13EBABEBABEBABE/58410A7A/Headers/00000001/dchd_savedata.header"}) {
    std::vector<char> data(1 << 20);  // the save has 17 KB
    size_t size = 0;
    if (FILE* in = std::fopen((std::string("sdmc:/switch/cvhd/user") + file).c_str(), "rb")) {
      size = std::fread(data.data(), 1, data.size(), in);
      std::fclose(in);
    }
    const std::filesystem::path to = std::string(kBenchUser) + file;
    std::error_code ec;
    std::filesystem::create_directories(to.parent_path(), ec);
    bool ok = false;
    if (size) {
      if (FILE* out = std::fopen(to.string().c_str(), "wb")) {
        ok = std::fwrite(data.data(), 1, size, out) == size;
        ok &= std::fclose(out) == 0;
      }
    }
    std::printf("[nx] bench: save copy %s: %zu bytes%s\n", to.string().c_str(), size, ok ? "" : ", NOT COPIED");
  }
}
}  // namespace

extern "C" bool rex_nx_bench_load(void);  // switch/host/input/nx_input_driver.cpp

int main(int argc, char* argv[]) {
  // Defaults for the console; a cvhd.toml next to the NRO or arguments from hbmenu override them.
  std::vector<std::string> args(argv, argv + argc);
  if (args.empty()) {
    // Eden starts the NRO with no arguments at all; cvar::Init skips argv[0] as the program name.
    args.push_back("cvhd");
  }
  // No-GPU mode (Eden, which cannot run NVK): the file sdmc:/switch/cvhd/nogpu selects the plugin's
  // null backend: the command processor consumes the ring buffer and fires vblanks, nothing is drawn,
  // no presenter; the XEX, the kernel, memory, threads, files and input are real.
  const bool no_gpu = access("sdmc:/switch/cvhd/nogpu", F_OK) == 0;
  // The native renderer (src/gpu/deko3d_backend.cpp): the file sdmc:/switch/cvhd/deko3d selects it
  // (it wins over nogpu, so Eden's staging can keep both files).
#ifdef __SWITCH2__
  const bool deko3d = false;  // Switch 2: the SDK's Vulkan renderer only; the folder may come from a Switch 1 card
#else
  const bool deko3d = access("sdmc:/switch/cvhd/deko3d", F_OK) == 0;
#endif
  // Extra arguments, one per line, from sdmc:/switch/cvhd/args.txt (Eden gives no argv and the
  // config file path depends on argv[0]): e.g. --log_noisy=true --log_level=trace for a kernel trace.
  if (FILE* fp = std::fopen("sdmc:/switch/cvhd/args.txt", "r")) {
    char line[512];
    while (std::fgets(line, sizeof(line), fp)) {
      std::string a(line);
      while (!a.empty() && (a.back() == '\n' || a.back() == '\r' || a.back() == ' ')) a.pop_back();
      if (!a.empty() && a[0] != '#') args.push_back(a);
    }
    std::fclose(fp);
  }
  if (rex_nx_bench_load()) {  // whatever args.txt says: a bench run never writes the player's folder
    args.erase(std::remove_if(args.begin(), args.end(), [](const std::string& a) { return a.rfind("--user_data_root=", 0) == 0; }),
               args.end());
    args.push_back(std::string("--user_data_root=") + kBenchUser);
    bench_copy_save();
  }
  // The build is recompiled from the title update (0.0.2.4): without its files the game faults at start.
  for (const char* need : {"sdmc:/switch/cvhd/game/default.xexp", "sdmc:/switch/cvhd/update/data"}) {
    if (FILE* f = std::fopen(need, "rb")) std::fclose(f);
    else if (std::error_code ec; !std::filesystem::is_directory(need, ec))
      std::printf("[nx] WARNING: %s is missing: install the title update (README, Install)\n", need);
  }
  std::vector<const char*> defaults = {
      "--game_data_root=sdmc:/switch/cvhd/game",
      "--user_data_root=sdmc:/switch/cvhd/user",
      // The title update's data (the TU exe reads update:\data\...; without it it faults at once). The code is
      // recompiled from the TU exe, so game/ needs default.xexp and data/player_dll/*.dllp as well.
      "--update_data_root=sdmc:/switch/cvhd/update",
      "--fullscreen=true",
      "--log_file=sdmc:/switch/cvhd/cvhd_rex_log.txt",
      "--gpu_plugin=xenos",
      // The full XBLA licence (the SDK's default 0 made the game run as a trial: "Not available in the trial").
      "--license_mask=4294967295",
      // No ImGui under deko3d: the game's message boxes (save data) are answered with their defaults.
      "--headless=true",
      // The guest clock without its mutex (rex::chrono::UpdateGuestClock locks one per mftb; console 0.177: the
      // game's workers waited on it in 5% of their samples). The time scalar is 1 here, so nothing is lost.
      "--clock_no_scaling=true",
#ifdef __SWITCH2__
      // The guest memory's GPU copy as one plain 512 MB buffer: no reference port binds sparse memory with OunceVK.
      "--vulkan_sparse_shared_memory=false",
#endif
  };
  if (deko3d) {
    defaults.push_back("--gpu_backend=deko3d");
  } else if (no_gpu) {
    defaults.push_back("--gpu_backend=null");
  }
  for (const char* d : defaults) {
    std::string key(d, std::string(d).find('='));
    bool given = false;
    for (const auto& a : args) {
      if (a.compare(0, key.size(), key) == 0) given = true;
    }
    if (!given) args.push_back(d);
  }
  std::vector<char*> argv_ptrs;
  for (auto& a : args) argv_ptrs.push_back(a.data());
  std::printf("[nx] %zu arguments:", args.size());
  for (const auto& a : args) std::printf(" %s", a.c_str());
  std::printf("\n");
  std::fflush(stdout);

  auto remaining = rex::cvar::Init(int(argv_ptrs.size()), argv_ptrs.data());
  rex::cvar::ApplyEnvironment();
  rex::InitLoggingEarly();
  step("cvars and logging up");

  int result;
  {
#ifdef __SWITCH2__
    // Never destroyed: a thread that outlives the teardown may still call it (switch2/host/nx2_exit.cpp ends it).
    rex::ui::NXWindowedAppContext& app_context = *new rex::ui::NXWindowedAppContext;
#else
    rex::ui::NXWindowedAppContext app_context;
#endif
    if (!app_context.Initialize()) {
      return EXIT_FAILURE;
    }
    std::unique_ptr<rex::ui::WindowedApp> app = rex::ui::GetWindowedAppCreator()(app_context);
    const auto& option_names = app->GetPositionalOptions();
    std::map<std::string, std::string> parsed;
    size_t count = std::min(remaining.size(), option_names.size());
    for (size_t i = 0; i < count; ++i) {
      parsed[option_names[i]] = remaining[i];
    }
    app->SetParsedArguments(std::move(parsed));
    step("app created, OnInitialize (window, Vulkan, runtime, XEX)");
    if (app->OnInitialize()) {
      step("OnInitialize done, entering the UI loop");
      result = app_context.RunMainMessageLoop();
      step("UI loop ended");
    } else {
      step("OnInitialize failed");
      result = EXIT_FAILURE;
    }
#ifdef __SWITCH2__
    rex_nx2_end_title();
#endif
    app->InvokeOnDestroy();
    step("app destroyed");
#ifdef __SWITCH2__
    app.release();  // as the context above; then main returns to the loader
#endif
  }
  return result;
}
