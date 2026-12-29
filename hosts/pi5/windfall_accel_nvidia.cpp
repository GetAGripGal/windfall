// SPDX-License-Identifier: MIT
// WindfallAccelerator for Nvidia cards on the Pi 5. The AMD build has none of this one's host window, turns and channels,
// and pcie1.cpp publishes only one of the two.
#define WF_PI5_NVIDIA
#define publish publish_nvidia
#include "../../kernel/windfall_accel.cpp"
