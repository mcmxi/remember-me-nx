#pragma once
// Route steering for recorded pad replays (input_record / input_play; remember-me-nx gate 7, 2026-12-18).
//
// A replay of recorded pad input is open-loop: the same stick values at the same times do not put the player in the
// same place twice (frame-time jitter at each stick change, camera auto-turn, load-time differences before the walk).
// On Remember Me 3 of 9 console replays missed their trigger and the stand spot moved fps by 2 fps.
//
// A port that can read the game's camera calls SetRoutePose about once a frame. The Switch input driver then:
//   - input_record: writes the camera path beside the route (<route>.pose), for steering later;
//   - input_play_pose_out: writes the camera path of a replay (a good replay becomes the reference path);
//   - input_play_steer: steers the replay onto a reference path (left stick while walking, back to the spot and the
//     camera's facing while standing).
// Pose file lines: "<route ms>\t<x> <y> <z> <yaw_deg> <pitch_deg>".
// Process and calibration: I:\Claude\playbooks\switch-port-replay-benchmark\README.md
#include <cstdint>

namespace rex::input {

struct RoutePose {
  float x = 0, y = 0, z = 0;  // camera position in game units, z up
  float yaw_deg = 0;          // camera facing in the x/y plane: atan2(forward.y, forward.x)
  float pitch_deg = 0;        // asin(forward.z)
  uint64_t serial = 0;        // 0 = never set; +1 at each SetRoutePose
  int64_t steady_ns = 0;      // std::chrono::steady_clock time of the last SetRoutePose
};

// Any thread. Cheap; still, call it at most about once a frame (see RoutePoseWanted).
void SetRoutePose(float x, float y, float z, float yaw_deg, float pitch_deg);
// False if no pose was ever set.
bool GetRoutePose(RoutePose &out);
// True when a route cvar needs the pose (set by the input driver when it reads its cvars). A port can skip its camera
// read when this is false.
bool RoutePoseWanted();
void SetRoutePoseWanted(bool wanted);

}  // namespace rex::input
