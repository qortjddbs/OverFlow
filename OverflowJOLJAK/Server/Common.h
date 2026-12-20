#pragma once
#include <winsock2.h>       // 함수 선언만 가져오기
#include <ws2tcpip.h>
#include <windows.h>

#include <atomic>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>
#include <chrono>
#include <cmath>
#include <algorithm>
#include <cstdio>
#include <array>
#include <random>
#include <numbers>

#include "..\Shared\Protocol.h"

#include "PlanetGen.h"
#include "VoxelField.h"

#pragma comment(lib, "Ws2_32.lib")      // winsock2.h의 진짜 코드 가져오기

// constexpr -> 컴파일할 때 이미 확정되는 상수 (배열 크기에 넣어야 하기 때문 + 실수 방지)
// 실수 = 런타임에만 정해지는 값을 넣으면 컴파일 에러를 띄워줌. (그냥 const는 이게 안됨)

// 네트워크 관련 상수들
constexpr unsigned short LISTEN_PORT = 7777;
constexpr int MAX_BUF_SIZE = 4096;
constexpr int HEADER_SIZE = sizeof(PACKET_HEADER);
// 클라 -> 서버 패킷 중 제일 큰 것 (클라 -> 서버 패킷을 새로 만들면 이 목록에 꼭 추가할 것)
constexpr int MAX_PACKET_SIZE = static_cast<int>((std::max)({
    sizeof(cs_packet_player_move),
    sizeof(cs_packet_player_attack),
    sizeof(cs_packet_player_fire),
    sizeof(cs_packet_dig),
    sizeof(cs_packet_build),
    sizeof(cs_packet_terrain_edit),
    sizeof(cs_packet_terrain_want),
    sizeof(cs_packet_craft),
    sizeof(cs_packet_object_grab),
    sizeof(cs_packet_object_drag),    
    sizeof(cs_packet_craft_cancel),
    sizeof(cs_packet_item_move),        
    sizeof(cs_packet_cable_grab),       
    sizeof(cs_packet_cable_drag),       
    sizeof(cs_packet_cable_release) }));
constexpr int PREV_BUF_SIZE = MAX_BUF_SIZE + MAX_PACKET_SIZE;

// 플레이어 관련 상수들
constexpr float PLAYER_ATTACK_DAMAGE = 40.f;
constexpr float PLAYER_MAX_HP = 100.f;
constexpr float PLAYER_RESPAWN_TIME = 3.f;
constexpr float PLAYER_SPAWN_X = 566.030103f;
constexpr float PLAYER_SPAWN_Y = 480.403703f;
constexpr float PLAYER_SPAWN_Z = 50674.035581f;
constexpr float PLAYER_INVULN_TIME = 1.f;

// 아이템(채집) 관련 상수들
constexpr int DIG_MIN_INTERVAL_MS = 90;                     // 서버가 받아주는 파기/쌓기 최소 간격 (클라 VoxelCooldown 0.1초보다 살짝 여유)
constexpr double SOIL_UNITS_PER_M3 = 1000.0 / 600.0;        // 통 하나(1000) = 600 m^3 (대략 꾹 누르고 1분)

// 자원 배치 (자원 무리를 행성 곳곳에 흩뿌림)
constexpr int   RESOURCE_DEPOSIT_COUNT = 80;                // 행성 전체 자원 무리 수
constexpr int   RESOURCE_DEMO_DEPOSIT_COUNT = 24;            // 플레이어 시작 위치 근처 자원 무리 수 (시연용)
constexpr float RESOURCE_DEMO_SPREAD_CM = 1500.f;           // 자원 무리가 흩어지는 범위 (시작 위치에서 약 15m - 시연용)
constexpr unsigned int RESOURCE_SEED = 20261118;            // 자원 배치용 고정 시드. 바꾸면 행성 전체 배치가 바뀜

// 자원 무리 / 자원
constexpr float DEPOSIT_CLUSTER_RADIUS = 150.f;                     // 자원 무리 중심에서 자원이 흩어지는 반경 (cm)
constexpr int   DEPOSIT_PIECES_MIN = 10;                            // 자원 무리 하나의 최소 자원 수
constexpr int   DEPOSIT_PIECES_MAX = MAX_DEPOSIT_PIECES;            // 자원 무리 하나의 최대 자원 수 (unsigned short -> 16개)
constexpr float PIECE_SCALE_MIN = 0.6f;                             // 자원 크기 최소 배율 (축마다 따로 뽑음)
constexpr float PIECE_SCALE_MAX = 1.6f;                             // 자원 크기 최대 배율
constexpr float PIECE_TILT_MAX = 0.45f;                             // 자원 기울기 최대 (약 25도)
constexpr float PIECE_SINK_MAX = 0.6f;                              // 자원 높이의 최대 60%까지 땅에 묻힘
constexpr float PIECE_GAUGE_BASE = 25.f;                            // 기본 크기(1,1,1) 자원 하나를 먹으면 오르는 게이지
constexpr float PIECE_GAUGE_EXP = 0.6f;                             // 부피^0.6 -> 모든 축 2배인 자원은 약 3.5배
constexpr float PIECE_EXPOSE_INSET = 0.7f;                          // 드러남 검사점 위치: 자원 상자 겉면의 70% 안쪽

// 레진 메시 크기 (배율 1 기준, cm)
constexpr float RESIN_HALF_X = 53.f;
constexpr float RESIN_HALF_Y = 55.5f;
constexpr float RESIN_HALF_Z = 44.5f;
constexpr float RESIN_PIVOT_TO_CENTER_Z = 44.5f;  // 메시 기준점이 바닥 중앙이라, 몸통 중심까지 반높이만큼 위

// 모듈(시설) 관련 상수들
constexpr float START_PRINTER_DIST_CM = 500.f;   // 시작 위치에서 소형 프린터까지 거리 (5m)
constexpr float START_HABITAT_DIST_CM = 800.f;   // 시작 위치에서 거주지까지 거리 (8m. 프린터와 3m 간격)

// 몬스터 관련 상수들
constexpr int MAX_MONSTERS = 10;
// 슬라임 무리 중심: 시작 위치에서 x 방향으로 100m (땅에 붙이면 실제 표면 거리 약 99m)
constexpr float MONSTER_SPAWN_POSITION_X = PLAYER_SPAWN_X + 10000.f;
constexpr float MONSTER_SPAWN_POSITION_Y = PLAYER_SPAWN_Y;
constexpr float MONSTER_SPAWN_POSITION_Z = PLAYER_SPAWN_Z;
constexpr float MONSTER_SPAWN_MIN_RADIUS = 300.f;
constexpr float MONSTER_SPAWN_MAX_RADIUS = 1500.f;
constexpr float MONSTER_CHASE_RANGE = 1000.f;
constexpr float MONSTER_ATTACK_RANGE = 100.f;
constexpr float MONSTER_ATTACK_COOL = 1.f;
constexpr float MONSTER_ATTACK_DAMAGE = 20.f;
constexpr int MONSTER_HEARTBEAT = 100;
constexpr float MONSTER_MOVE_SPEED = 20.f;
constexpr float MONSTER_HIT_RADIUS = 60.f;   // 몸통 공 반지름(cm).클라 슬라임 크기에 맞출 것
constexpr float MONSTER_GRAVITY = 980.f;  // 중력 가속도 (cm/s^2)
constexpr float MONSTER_STEP_CM = 100.f;    // 걸을 때 이 높이까지의 오르막/내리막은 땅에 붙어서 이동. 이보다 높은 벽은 못 오름
constexpr float GROUND_PROBE_STEP_CM = 100.f;   // 땅을 찾을 때 한 번에 확인하는 간격 (= 복셀 1칸). 더 키우면 얇은 땅을 뚫고 지나갈 수 있음

// x, y, z를 한 덩어리로 다루려고 만든 구조체. a + b, a * 2 처럼 쓸 수 있게 연산자를 정의해 둔다.
struct V3 { float x, y, z; };
inline V3       operator+(V3 a, V3 b) { return { a.x + b.x, a.y + b.y, a.z + b.z }; }       // 더하기
inline V3       operator-(V3 a, V3 b) { return { a.x - b.x, a.y - b.y, a.z - b.z }; }       // 빼기
inline V3       operator*(V3 a, float s) { return { a.x * s, a.y * s, a.z * s }; }          // 길이 늘이기/줄이기
inline float    dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }               // 내적
inline V3       cross(V3 a, V3 b) { return { a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x }; }   // 외적 (두 방향에 모두 수직인 방향)
inline V3       normalize(V3 a) { const float l = std::sqrt(dot(a, a)); return l > 0.f ? a * (1.f / l) : a; }           // 길이 1로

// up에 수직인 두 방향 (그 자리에서 땅과 나란한 두 방향)
inline void tangent_basis(V3 up, V3& t1, V3& t2)
{
    const V3 a = std::fabs(up.z) > 0.9f ? V3{ 1, 0, 0 } : V3{ 0, 0, 1 };   // up과 거의 같은 방향은 피해서 아무 방향 하나
    t1 = normalize(cross(a, up));
    t2 = cross(up, t1);
}

enum enumOperation      // 얘는 내부에서만 쓰이는 값이라 따로 명시하지 않음
{
    OP_RECV,
    OP_SEND
};

struct EXP_OVER
{
    WSAOVERLAPPED  m_wsaOver;
    WSABUF         m_wsaBuf;
    char           m_netbuf[MAX_BUF_SIZE];
    enumOperation  m_Operation;
};

// 빈 칸 N개 (item_slot_net은 공유 헤더라 기본값을 못 넣어서 여기서 만든다)
template <size_t N>
std::array<item_slot_net, N> empty_slots()
{
    std::array<item_slot_net, N> a{};
    for (item_slot_net& s : a) s.m_item = ITEM_NONE;
    return a;
}

struct SESSION
{
    int         m_id = 0;
    SOCKET      m_s = INVALID_SOCKET;
    std::string m_addr; // 로그 출력용 "IP:포트" 문자열 (실제 통신에는 안 쓰임)
    EXP_OVER    m_recv_over{};

    char m_prev_buf[PREV_BUF_SIZE]{};
    int  m_prev_size = 0;

    float m_hp = 100.f;

    float m_x = 0.f;
    float m_y = 0.f;
    float m_z = 0.f;

    // 클라이언트에서 캐릭터가 바라보는 방향 동기화하기 위한 변수
    float m_pitch = 0.f;
    float m_yaw = 0.f;
    float m_roll = 0.f;

    int m_visual = 0;       // 일단 임시로 생성. 나중가면 enum으로 따로 만들어야될듯. (디폴트 0 -> 기본 캐릭터)

    std::chrono::steady_clock::time_point m_last_hit_time{};

    std::array<item_slot_net, INVENTORY_SLOTS> m_slots = empty_slots<INVENTORY_SLOTS>();     // 가방 24칸. 칸마다 1개
    std::chrono::steady_clock::time_point m_last_dig_time{};        // 마지막으로 받아준 파기/쌓기 시각
    int m_held_object = NO_HOLDER;                                  // 지금 잡고 있는 시설 id (없으면 NO_HOLDER). 한 번에 하나만 잡을 수 있다
    int m_cable_origin = NO_HOLDER;                                 // 잡고 있는 케이블의 원점 시설 id (없으면 NO_HOLDER)
    unsigned char m_cable_port = 0;                                 // 원점 포트 번호
    std::array<double, ITEM_COUNT> m_item_frac{};                   // 흙 자투리 (1 단위가 안 돼서 남은 흙. 다음 파기에 이어서 쌓임)
    std::array<float, ITEM_COUNT> m_gauge{};                        // 아이템별 게이지 (GAUGE_MAX 넘으면 1개 지급, 남은 건 이월)

    // ==============================================================
    FClientTerrainState m_terrain;   // 이 클라가 가진 청크 버전
    // ==============================================================
};

enum MonsterState
{
    IDLE,
    CHASE,
    ATTACK
};

struct MONSTER
{
    int m_id = 0;
    unsigned int m_monster_type = 0;     // pragma pack이 없어 unsigned char로 해도 4바이트로 들어감. 그래서 그냥 unsigned int로
    float m_x = 0.f;
    float m_y = 0.f;
    float m_z = 0.f;
    float m_hp = 0.f;

    MonsterState m_state = IDLE;
    int m_target_id = 0;
    std::chrono::steady_clock::time_point m_last_attack;        // 항상 앞으로만 흐르는 시계(steady_clock)로 잰, 특정 시각 하나(time_point)

    float m_fall_speed = 0.f;   // 지금 떨어지는 속도 (cm/s). 행성 중심 쪽이 +
    bool m_on_ground = false;   // 땅에 서 있는지
};

enum TerrainEditType
{
    DIG,
    BUILD,
    FLAT
};

struct TERRAIN_EDIT
{
    int m_edit_type;
    float m_x, m_y, m_z;
};

// 자원 하나 (레진 메시 하나)
struct DEPOSIT_PIECE
{
    V3    P{};                              // 기준점 = 메시 바닥 중앙 (cm)
    V3    X{}, Z{};                         // 자원의 로컬 X축, Z축 방향 (길이 1). Y축은 Z × X로 계산
    float sx = 1.f, sy = 1.f, sz = 1.f;     // 축별 크기 배율
    bool  alive = true;                     // 아직 안 먹혔으면 true
};

// 자원 무리 하나 (자원 10~16개가 모인 한 자리)
struct DEPOSIT
{
    int           m_id = 0;                 // 자원 무리 번호 (클라와 주고받을 때 씀. 1부터)
    unsigned char m_item = ITEM_RESIN;      // 어떤 종류인지 (ITEM_TYPE)
    V3            m_center{};               // 자원 무리 중심 (땅 표면, cm)
    std::vector<DEPOSIT_PIECE> m_pieces;    // 이 자원 무리의 자원들
};

// 모듈 (시설)
struct OBJECT
{
    int m_id;
    unsigned char m_type;           // OBJECT_TYPE
    V3 m_pos;                       // 바닥 중앙 위치
    V3 m_x;                         // 앞 방향 (땅과 나란함)
    V3 m_z;                         // 위 방향 (= 그 자리에서의 행성 바깥 방향)
    int m_holder = NO_HOLDER;       // 잡고 있는 플레이어 id
    int m_parent = NO_PARENT;       // 장착된 플랫폼(거주지) id. NO_PARENT면 땅에 놓임
    unsigned char m_slot = 0;       // 부모의 몇 번 슬롯에 꽂혔는지 (m_parent가 NO_PARENT면 의미 없음)
    unsigned char m_power_state = PWR_NONE;   // 마지막으로 보낸 전력 상태
    float m_power_ratio = 0.f;                // 마지막으로 보낸 전력 비율 (진행 속도에 곱함)
    unsigned char m_proc_state = PROC_IDLE;   // 시간 걸리는 일의 상태 (PROCESS_STATE)
    unsigned char m_proc_detail = 0;          // 프린터: 레시피 번호
    float m_proc_done = 0.f;                  // 지금까지 채운 U
    float m_proc_total = 0.f;                 // 완료에 필요한 U
    std::array<item_slot_net, PRINTER_INPUT_SLOTS> m_in = empty_slots<PRINTER_INPUT_SLOTS>(); // 넣는 칸 (시설마다 in_slots개만 씀)
    item_slot_net m_out = { ITEM_NONE, 0 };   // 완성 칸 (용광로)
    int m_proc_owner = -1;                    // 제작을 시작한 플레이어 (결과가 아이템이면 이 사람 가방으로)
};

// 케이블: a의 a_port번 포트 - b의 b_port번 포트
struct CABLE
{
    int a;
    unsigned char a_port;
    int b;
    unsigned char b_port;
};

// 잠금 순서 규칙: 두 개를 같이 잡을 땐 항상 g_player_lock 먼저 (플레이어 -> 몬스터, 플레이어 -> 시설)
// inline: 여러 파일이 include해도 컴파일러가 알아서 하나로 합쳐 줌
inline FPlanetGen  g_planet("../Config/Planet.cfg");        // 서버가 켜질 때 딱 한 번 만들어짐. Planet.cfg를 읽고 노이즈 계산기 준비. 이후로는 좌표 값 알려주는 역할만
inline FVoxelField g_field(g_planet);                       // 편집된 상자들을 보관하는 곳. 아무도 안 건드린 칸의 값이 필요하면 g_planet에게 물어봄. 그래서 반드시 g_planet 아래에
inline std::mutex  g_edit_order_lock;                       // 편집 적용 + 방송 순서를 하나로 묶음

inline HANDLE g_h_iocp = nullptr;
inline SOCKET g_s_listen = INVALID_SOCKET;
inline std::atomic<int> g_next_id{ 1 }; // 클라이언트마다 겹치지 않는 id를 하나씩 나눠준다

inline std::mutex g_player_lock;                        // g_players 전체를 보호
inline std::unordered_map<int, SESSION> g_players;   // key = client id

// 땅에 떨어진 자원
struct GROUND_ITEM
{
    int m_id;
    item_slot_net m_content;
    V3 m_pos;                                                   // 바닥 위치
    int m_dropper = -1;                                         // 손으로 버린 사람 (잠깐 다시 못 줍게)
    std::chrono::steady_clock::time_point m_pickup_after{};
};

inline std::unordered_map<int, GROUND_ITEM> g_ground_items;    // g_player_lock이 함께 보호 (줍기·버리기는 항상 가방과 같이 바뀐다)
inline int g_next_ground_id = 0;

inline std::mutex g_monster_lock;
inline std::vector <MONSTER> g_monsters;

inline std::mutex g_terrain_lock;
inline std::vector<TERRAIN_EDIT> g_terrain_edits;

// 플레이어 및 몬스터 리스폰용 타이머
inline std::vector<std::pair<int, std::chrono::steady_clock::time_point>> g_pending_player_respawn;
inline std::vector<std::pair<int, std::chrono::steady_clock::time_point>> g_pending_monster_respawn;

inline std::mutex g_console_lock;                  // cout/cerr이 여러 스레드에서 섞이지 않게

inline std::mutex g_deposit_lock;          // g_deposits 전체를 보호
inline std::vector<DEPOSIT> g_deposits;    // 행성의 모든 자원 무리. 다 먹은 자원 무리는 목록에서 삭제 (번호는 칸 위치가 아니라 m_id)

inline std::mutex g_object_lock;
inline std::unordered_map<int, OBJECT> g_objects;      // 시설 id -> 시설
inline std::vector<CABLE> g_cables;     // g_object_lock이 함께 보호 (케이블은 시설끼리의 연결이라)
inline int g_next_object_id = 0;