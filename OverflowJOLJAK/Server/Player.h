#pragma once
#include "Common.h"

// 인벤토리를 바꾸고 본인에게 알린다. 반드시 g_player_lock을 잡은 상태에서 부를 것
void change_item(SESSION* s, unsigned char item, int delta);