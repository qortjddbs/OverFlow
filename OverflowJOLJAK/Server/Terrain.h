#pragma once
#include "Common.h"

// 위치를 그 방향의 땅 표면으로 옮긴다. 못 찾으면 false
bool snap_to_ground(float& x, float& y, float& z);