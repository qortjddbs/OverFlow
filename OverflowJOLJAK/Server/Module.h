// Module.h — 다른 파일이 부르는 모듈 함수만
#pragma once
#include "Common.h"

void spawn_initial_objects();												// main에서
void send_object_list(SESSION* s);											// 접속 시
void handle_craft(SESSION* p, const cs_packet_craft* pkt);					// 패킷 처리에서
void handle_object_grab(SESSION* p, const cs_packet_object_grab* pkt);		// 패킷 처리에서
void handle_object_drag(SESSION* p, const cs_packet_object_drag* pkt);		// 패킷 처리에서
void release_held_object(SESSION* p);										// 접속 끊김에서 (플레이어 잠금 필요)
void handle_cable_grab(SESSION* p, const cs_packet_cable_grab* pkt);
void handle_cable_drag(SESSION* p, const cs_packet_cable_drag* pkt);
void handle_cable_release(SESSION* p, const cs_packet_cable_release* pkt);
void power_loop();															// main에서 쓰레드로
void handle_craft_cancel(SESSION* p, const cs_packet_craft_cancel* pkt);	// 패킷 처리에서
void handle_item_move(SESSION* p, const cs_packet_item_move* pkt);		// 패킷 처리에서