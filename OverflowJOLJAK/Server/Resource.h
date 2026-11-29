#pragma once
#include "Common.h"

void absorb_pieces(SESSION* editor, float cx, float cy, float cz, float radius);
void send_deposit_list(SESSION* s);     // 접속 시 (accept_loop)
void spawn_initial_resources();          // 서버 시작 시 (main)