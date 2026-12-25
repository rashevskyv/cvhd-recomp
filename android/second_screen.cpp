// The native side of the second-screen panel (java/org/cvhdrecomp/SecondScreen.java): the achievement list and the
// subweapon experience setting. The panel's buttons are in touch_input_driver.cpp.

#include <algorithm>
#include <filesystem>
#include <mutex>
#include <string>

#include <jni.h>

#include <rex/cvar.h>
#include <rex/system/achievement_manager.h>

REXCVAR_DECLARE(int32_t, subweapon_exp);  // src/guest_hooks.cpp

namespace {

// A copy for the Java UI thread: it never touches the runtime, which another thread destroys at the end.
std::mutex g_mutex;
std::string g_achievements;  // one line each: 1 or 0 (unlocked), name, description, gamerscore; tabs between
std::filesystem::path g_config;

void Publish(rex::system::AchievementManager& manager) {
  std::string text;
  for (const auto& a : manager.ListAchievements()) {
    const bool unlocked = manager.IsUnlocked(a.id);
    const std::string& what =
        unlocked || a.unachieved_description.empty() ? a.description : a.unachieved_description;
    std::string line = (unlocked ? "1\t" : "0\t") + a.label + "\t" + what;
    std::replace(line.begin(), line.end(), '\n', ' ');
    text += line + "\t" + std::to_string(a.gamerscore) + "\n";
  }
  std::lock_guard<std::mutex> lock(g_mutex);
  g_achievements = std::move(text);
}

}  // namespace

void CvhdSecondScreenStart(rex::system::AchievementManager& achievements, const std::filesystem::path& config) {
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_config = config;
  }
  Publish(achievements);
  achievements.RegisterUnlockCallback(
      [&achievements](const rex::system::AchievementEvent&) { Publish(achievements); });
}

extern "C" JNIEXPORT jstring JNICALL Java_org_cvhdrecomp_SecondScreen_nativeAchievements(JNIEnv* env, jclass) {
  std::lock_guard<std::mutex> lock(g_mutex);
  return env->NewStringUTF(g_achievements.c_str());
}

// value 0 only reads. 0 comes back until the game has started: cvhd.toml is loaded then.
extern "C" JNIEXPORT jint JNICALL Java_org_cvhdrecomp_SecondScreen_nativeSubweaponExp(JNIEnv*, jclass, jint value) {
  std::lock_guard<std::mutex> lock(g_mutex);
  if (g_config.empty()) return 0;
  if (value > 0) {
    REXCVAR_SET(subweapon_exp, std::clamp<int32_t>(value, 1, 100));
    rex::cvar::SaveConfig(g_config);
  }
  return REXCVAR_GET(subweapon_exp);
}
