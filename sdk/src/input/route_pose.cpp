// Route steering: the game camera handed from the port to the input driver (see rex/input/route_pose.h).
#include <rex/input/route_pose.h>

#include <atomic>
#include <chrono>
#include <mutex>

namespace rex::input {
namespace {
std::mutex g_pose_mutex;
RoutePose g_pose;
std::atomic<bool> g_pose_wanted{false};
}  // namespace

void SetRoutePose(float x, float y, float z, float yaw_deg, float pitch_deg) {
  const int64_t now = std::chrono::duration_cast<std::chrono::nanoseconds>(
                          std::chrono::steady_clock::now().time_since_epoch())
                          .count();
  std::lock_guard<std::mutex> lock(g_pose_mutex);
  g_pose.x = x;
  g_pose.y = y;
  g_pose.z = z;
  g_pose.yaw_deg = yaw_deg;
  g_pose.pitch_deg = pitch_deg;
  g_pose.steady_ns = now;
  ++g_pose.serial;
}

bool GetRoutePose(RoutePose &out) {
  std::lock_guard<std::mutex> lock(g_pose_mutex);
  out = g_pose;
  return g_pose.serial != 0;
}

bool RoutePoseWanted() { return g_pose_wanted.load(std::memory_order_relaxed); }
void SetRoutePoseWanted(bool wanted) { g_pose_wanted.store(wanted, std::memory_order_relaxed); }

}  // namespace rex::input
