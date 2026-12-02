#pragma once
#include "Common.h"

// 인벤토리를 바꾸고 본인에게 알린다. 반드시 g_player_lock을 잡은 상태에서 부를 것
// 가방 함수는 전부 g_player_lock을 잡은 상태에서 부를 것 (send_inventory만 예외)
void send_inventory(SESSION* s);                                            // 접속 시
int  count_item(const SESSION* s, unsigned char item);
bool add_item(SESSION* s, unsigned char item, unsigned short value = 0);    // 빈 칸 없으면 false
bool remove_items(SESSION* s, unsigned char item, int count);               // 모자라면 안 빼고 false
int  soil_total(const SESSION* s);
int  add_soil(SESSION* s, int amount);                                      // 실제로 넣은 양
int  take_soil(SESSION* s, int amount);                                     // 실제로 쓴 양
void update_position(SESSION* me);                                          // 이동 패킷 처리에서
void add_player_notification(SESSION* p);                                    // 접속 시
void broadcast_fire_event(SESSION* shooter, const cs_packet_player_fire* pkt); // 발사 패킷 처리에서
void drop_at(V3 pos, item_slot_net content, int dropper);                   // dropper는 잠깐 못 줍는다 (-1이면 없음)
void drop_to_ground(SESSION* s, item_slot_net content, bool by_hand);       // by_hand면 버린 본인은 잠깐 못 줍는다
void pickup_ground_items(SESSION* s);                                       // 이동 패킷마다
void resnap_ground_items(V3 center, float radius);                          // 지형이 바뀐 뒤
void send_ground_items(SESSION* s);                                         // 접속 시 (g_player_lock을 안에서 잡는다)
void send_inventory_slot(SESSION* s, int i);                                // 가방 칸을 직접 바꾼 뒤 알릴 때