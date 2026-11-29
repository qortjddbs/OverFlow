#pragma once
#include "Common.h"

// 인벤토리를 바꾸고 본인에게 알린다. 반드시 g_player_lock을 잡은 상태에서 부를 것
void change_item(SESSION* s, unsigned char item, int delta);
void update_position(SESSION* me);                                          // 이동 패킷 처리에서
void add_player_notification(SESSION* p);                                    // 접속 시
void broadcast_fire_event(SESSION* shooter, const cs_packet_player_fire* pkt); // 발사 패킷 처리에서