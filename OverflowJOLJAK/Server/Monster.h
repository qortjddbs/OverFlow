#pragma once
#include "Common.h"

void handle_player_attack(SESSION* attacker, cs_packet_player_attack* pkt);  // 패킷 처리에서
void send_monster_list(SESSION* p);                                          // 접속 시