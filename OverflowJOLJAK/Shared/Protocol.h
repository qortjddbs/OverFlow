#pragma once

// 헤더: 패킷 전체 크기(size) + 패킷 종류(type) 모든 패킷은 이 헤더로 시작
#pragma pack(push, 1)   // 패딩 (컴파일러가 자동으로 끼워넣는 빈 공간 - 성능을 위해) 없애기
struct PACKET_HEADER
{
    unsigned short m_size;  // 2바이트
    unsigned char  m_type;  // 1바이트
};

struct cs_packet_player_move : PACKET_HEADER   // 3 + 24바이트
{
    float m_x, m_y, m_z;
    float m_pitch, m_yaw, m_roll;
};

struct sc_packet_add_player : PACKET_HEADER     // 3 + 32바이트
{
    int m_id;
    int m_visual;
    float m_x, m_y, m_z;
    float m_pitch, m_yaw, m_roll;
};

struct sc_packet_player_position : PACKET_HEADER       // 3 + 28바이트
{
    int m_id;
    float m_x, m_y, m_z;
    float m_pitch, m_yaw, m_roll;
};

struct sc_packet_remove_player : PACKET_HEADER      // 3 + 4바이트
{
    int m_id;
};

struct sc_packet_monster_spawn : PACKET_HEADER      // 3 + 21바이트
{
    int m_id;
    unsigned char m_monster_type;
    float m_x, m_y, m_z;
    float m_hp;
};

struct sc_packet_monster_position : PACKET_HEADER   // 3 + 16바이트
{
    int m_id;
    float m_x, m_y, m_z;
};

struct sc_packet_monster_attack : PACKET_HEADER     // 3 + 8바이트
{
    int m_id;
    int m_target_id;
};

struct cs_packet_player_attack : PACKET_HEADER      // 3 + 28바이트
{
    int m_target_monster_id; // 추가
    float m_origin_x, m_origin_y, m_origin_z;   // 발사 원점
    float m_dir_x, m_dir_y, m_dir_z;            // 발사 방향
};

struct sc_packet_monster_hp : PACKET_HEADER         // 3 + 8바이트
{
    int m_id;
    float m_hp;
};

struct sc_packet_monster_remove : PACKET_HEADER     // 3 + 4바이트
{
    int m_id;
};

struct cs_packet_player_fire : PACKET_HEADER        // 3 + 24바이트
{
    float m_muzzle_x, m_muzzle_y, m_muzzle_z;
    float m_dir_x, m_dir_y, m_dir_z;
};

struct sc_packet_player_fire : PACKET_HEADER        // 3 + 28바이트
{
    int m_shooter_id;
    float m_muzzle_x, m_muzzle_y, m_muzzle_z;
    float m_dir_x, m_dir_y, m_dir_z;
};

struct cs_packet_dig : PACKET_HEADER                // 3 + 12바이트
{
    float m_x, m_y, m_z;
};

struct cs_packet_build : PACKET_HEADER              // 3 + 12바이트
{
    float m_x, m_y, m_z;
};

struct sc_packet_dig : PACKET_HEADER                // 3 + 12바이트
{
    float m_x, m_y, m_z;
};

struct sc_packet_build : PACKET_HEADER              // 3 + 12바이트
{
    float m_x, m_y, m_z;
};

struct sc_packet_player_hp : PACKET_HEADER          // 3 + 12바이트
{
    int m_id;
    float m_hp;
    float m_damage;     // 플레이어가 입은 데미지
};

struct sc_packet_player_death : PACKET_HEADER          // 3 + 4바이트
{
    int m_id;
};

struct sc_packet_player_respawn : PACKET_HEADER         // 3 + 20바이트
{
    int m_id;
    float m_x, m_y, m_z;
    float m_hp;
};

struct sc_packet_your_id : PACKET_HEADER                  // 3 + 4바이트
{
    int m_id;
};

#pragma pack(pop)   // 여기까지만 적용

enum PACKET_TYPE : unsigned char    // 네트워크를 통해 밖으로 나가기 때문에 타입(크기) 명시
{
    PKT_C2S_PLAYER_MOVE = 1,
    PKT_S2C_ADD_PLAYER = 2,
    PKT_S2C_PLAYER_POSITION = 3,
    PKT_S2C_REMOVE_PLAYER = 4,
    PKT_S2C_MONSTER_SPAWN = 5,
    PKT_S2C_MONSTER_POSITION = 6,
    PKT_S2C_MONSTER_ATTACK = 7,
    PKT_C2S_PLAYER_ATTACK = 8,
    PKT_S2C_MONSTER_HP = 9,
    PKT_S2C_MONSTER_REMOVE = 10,
    PKT_C2S_FIRE = 11,
    PKT_S2C_PLAYER_FIRE = 12,
    PKT_C2S_DIG = 13,
    PKT_C2S_BUILD = 14,
    PKT_S2C_DIG = 15,
    PKT_S2C_BUILD = 16,
    PKT_S2C_PLAYER_HP = 17,
    PKT_S2C_PLAYER_DEATH = 18,
    PKT_S2C_PLAYER_RESPAWN = 19,
    PKT_S2C_YOUR_ID = 20,
    PKT_C2S_TERRAIN_EDIT = 21,
    PKT_S2C_TERRAIN_EDIT = 22,
    PKT_S2C_TERRAIN_CHUNK = 23,
    PKT_C2S_TERRAIN_WANT = 24,
    PKT_S2C_ITEM_CHANGE = 25,
    PKT_S2C_DEPOSIT_ADD = 26,
    PKT_S2C_PIECE_ABSORB = 27,
    PKT_S2C_GAUGE = 28,
    PKT_S2C_OBJECT_ADD = 29,
    PKT_S2C_OBJECT_MOVE = 30,
    PKT_S2C_OBJECT_REMOVE = 31,
    PKT_S2C_OBJECT_HOLD = 32,
    PKT_S2C_CRAFT_RESULT = 33,
    PKT_C2S_CRAFT = 34,
    PKT_C2S_OBJECT_GRAB = 35,
    PKT_C2S_OBJECT_DRAG = 36,

    // ---- 11/26 추가: 플랫폼 장착 / 케이블 / 전력 (ProtocolPower.h)
    PKT_S2C_MODULE_ATTACH = 37,
    PKT_S2C_MOUNT_RESULT = 38,
    PKT_S2C_CABLE_HOLD = 39,
    PKT_S2C_CABLE_DRAG = 40,
    PKT_S2C_CABLE = 41,
    PKT_S2C_POWER_STATE = 42,
    PKT_C2S_CABLE_GRAB = 43,
    PKT_C2S_CABLE_DRAG = 44,
    PKT_C2S_CABLE_RELEASE = 45,

    // ---- 11/26 추가: 시간 걸리는 제작 / 발전 / 제련 (ProtocolCraft.h, ProtocolPower.h)
    PKT_S2C_PROCESS_STATE = 46,
    PKT_C2S_CRAFT_CANCEL = 47,
    PKT_S2C_PLAYER_POWER = 48,

    // ---- 11/26 추가: 24칸 인벤토리 / 땅에 떨어진 자원 (ProtocolItem.h)
    PKT_S2C_SLOT = 49,
    PKT_C2S_ITEM_MOVE = 50,
    PKT_S2C_MOVE_RESULT = 51,
    PKT_S2C_GROUND_ITEM_ADD = 52,
    PKT_S2C_GROUND_ITEM_REMOVE = 53,
};

// 순서 중요: Item -> Craft -> Power (뒤 파일이 앞 파일의 enum을 쓴다)
#include "ProtocolTerrain.h"
#include "ProtocolItem.h"
#include "ProtocolCraft.h"
#include "ProtocolPower.h"