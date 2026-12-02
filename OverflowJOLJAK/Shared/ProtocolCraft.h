// 제작/설치물 패킷과 레시피 표 — Protocol.h 맨 아래, ProtocolItem.h 다음에 include
// 서버와 클라가 같이 쓰므로 언리얼 타입을 쓰지 말 것
#pragma once

// ---------------------------------------------------------------- 시설 종류
// 새 종류는 OBJ_COUNT 바로 위에 추가 (중간에 끼우면 번호가 밀린다)
// 크기(티어)·슬롯·포트·전력 수치는 ProtocolPower.h 의 OBJECT_SPECS 표에 있다
enum OBJECT_TYPE : unsigned char
{
    OBJ_SMALL_PRINTER = 0,     // 소형 프린터 (T1, 시작 시 배치)
    OBJ_SMALL_GENERATOR = 1,   // 소형 발전기 (T1, 유기물 연료)
    OBJ_MEDIUM_PRINTER = 2,    // 중형 프린터 (T2)
    OBJ_HABITAT = 3,           // 거주지 (시작 시 땅에 고정. 옮길 수 없음, T1 슬롯 2개, 플러그 4개) [11/26 추가]
    OBJ_MEDIUM_PLATFORM_A = 4, // 중형 플랫폼 A (칸 2개: 소형 모듈 2개 또는 중형 모듈 1개) [11/26 추가, 12/02 변경]
    OBJ_LARGE_PLATFORM_A = 5,  // 대형 플랫폼 A (T3 슬롯 1개)                          [11/26 추가]
    OBJ_SMELTING_FURNACE = 6,  // 용해 용광로 (T3, 넣는 칸 1 + 완성 칸 1)              [11/26 추가]
    OBJ_SMALL_PLATFORM = 7,    // 소형 플랫폼 (T1 슬롯 1개, 시작 시 배치)               [12/02 추가]

    OBJ_COUNT
};

// ---------------------------------------------------------------- 제작 결과
enum CRAFT_RESULT : unsigned char
{
    CRAFT_OK = 0,              // 제작 "시작" 성공 (완성은 sc_packet_process_state 로 알 수 있다)
    CRAFT_BAD_RECIPE,          // 없는 레시피 번호
    CRAFT_BAD_PRINTER,         // 없는 시설
    CRAFT_WRONG_STATION,       // 이 시설에서 만들 수 없는 레시피
    CRAFT_TOO_FAR,             // 시설에서 너무 멂
    CRAFT_NO_MATERIAL,         // 넣는 칸의 재료가 레시피와 다름 (가방 제작은 가방에 재료 부족)
    CRAFT_NO_SPACE,            // [사용 안 함] 11/27부터 완료 시 자리가 없어도 강제로 놓는다. 번호 유지용
    CRAFT_NOT_ACTIVE,          // 시설이 잡혀 있어서 사용할 수 없음
    CRAFT_BUSY,                // 이미 제작 중                         [11/26 추가]
    CRAFT_NOT_RUNNING,         // 취소 요청인데 제작 중이 아님          [11/26 추가]
};

// ---------------------------------------------------------------- 규칙 상수
constexpr float INTERACT_RANGE_CM = 500.f;    // 시설을 쓸 수 있는 거리
constexpr float CRAFT_SPAWN_DIST_CM = 300.f;    // 제작물이 시설 왼쪽 몇 cm에 생기는지 (자동 장착할 슬롯이 없을 때)
constexpr float OBJECT_MOVE_RANGE_CM = 1500.f;   // 잡기/끌기 가능 거리 (플레이어 기준)
constexpr float OBJECT_DRAG_INTERVAL = 0.1f;     // 끄는 중 위치 전송 간격 (초)
constexpr int   NO_HOLDER = -1;                  // 아무도 안 잡고 있음
constexpr int   NO_PARENT = -1;                  // 땅에 놓여 있음 (플랫폼에 장착되지 않음)
constexpr int   BACKPACK_STATION_ID = -2;        // cs_packet_craft 의 m_printer_id 로 쓰면 가방 제작

// ---------------------------------------------------------------- 레시피 표
// 서버: 검증과 차감 / 클라: 레시피 창 표시 (station이 같은 레시피만)
constexpr int MAX_RECIPE_INPUTS = 4;             // 재료 "종류" 수 한계
constexpr int PRINTER_INPUT_SLOTS = 4;           // 프린터 넣는 칸 수. 칸에 1개씩이라 레시피 재료 "총 개수"도 이 이하
constexpr unsigned char STATION_BACKPACK = 254;  // Recipe::station 값: 가방에서 제작

enum RECIPE_OUTPUT_KIND : unsigned char
{
    OUT_OBJECT = 0,            // 결과가 시설 (OBJECT_TYPE) -> 월드에 생김. 근처 빈 슬롯이 맞으면 자동 장착
    OUT_ITEM = 1,              // 결과가 아이템 (ITEM_TYPE) -> 가방 빈 칸으로. 꽉 차면 발밑에 떨어짐
};

struct RecipeInput
{
    unsigned char item;        // ITEM_TYPE
    unsigned char count;
};

struct Recipe
{
    unsigned char id;          // = RECIPES 배열의 칸 번호와 같게
    unsigned char station;     // 만드는 시설 (OBJECT_TYPE) 또는 STATION_BACKPACK
    unsigned char output_kind; // RECIPE_OUTPUT_KIND
    unsigned char output;      // OBJECT_TYPE 또는 ITEM_TYPE
    unsigned char num_inputs;
    RecipeInput   inputs[MAX_RECIPE_INPUTS];
};

// 재료와 제작 장소는 아스트로니어(나무위키 ASTRONEER/정보/모듈·플랫폼) 기준
constexpr Recipe RECIPES[] =
{
    { 0, OBJ_SMALL_PRINTER,  OUT_OBJECT, OBJ_SMALL_GENERATOR,   1, { { ITEM_COMPOUND, 1 } } },
    { 1, OBJ_SMALL_PRINTER,  OUT_OBJECT, OBJ_MEDIUM_PRINTER,    1, { { ITEM_COMPOUND, 2 } } },
    { 2, OBJ_SMALL_PRINTER,  OUT_OBJECT, OBJ_MEDIUM_PLATFORM_A, 1, { { ITEM_RESIN, 1 } } },
    { 3, OBJ_MEDIUM_PRINTER, OUT_OBJECT, OBJ_LARGE_PLATFORM_A,  1, { { ITEM_RESIN, 2 } } },
    { 4, OBJ_MEDIUM_PRINTER, OUT_OBJECT, OBJ_SMELTING_FURNACE,  2, { { ITEM_RESIN, 2 }, { ITEM_COMPOUND, 1 } } },
    { 5, STATION_BACKPACK,   OUT_ITEM,   ITEM_SMALL_CANISTER,   1, { { ITEM_RESIN, 1 } } },
    { 6, OBJ_SMALL_PRINTER,  OUT_ITEM,   ITEM_SMALL_CANISTER,   1, { { ITEM_RESIN, 1 } } },
};
constexpr int RECIPE_COUNT = static_cast<int>(sizeof(RECIPES) / sizeof(RECIPES[0]));

// 레시피 재료 총 개수 (프린터 에너지 계산과 칸 수 검사에 사용)
constexpr int recipe_total_inputs(const Recipe& r)
{
    int n = 0;
    for (int i = 0; i < r.num_inputs; ++i) n += r.inputs[i].count;
    return n;
}

// 프린터 레시피는 재료 총 개수가 넣는 칸 수 이하여야 한다 (칸에 1개씩)
constexpr bool recipes_fit_printer()
{
    for (const Recipe& r : RECIPES)
        if (r.station != STATION_BACKPACK && recipe_total_inputs(r) > PRINTER_INPUT_SLOTS) return false;
    return true;
}
static_assert(recipes_fit_printer(), "프린터 레시피 재료 총 개수가 PRINTER_INPUT_SLOTS를 넘음");

#pragma pack(push, 1)

// ---------------------------------------------------------------- 공통: 행성 위 위치/방향
// 위치(바닥 중앙) + 로컬 X축(앞) + 로컬 Z축(위). 클라는 MakeFromZX(Z, X)로 회전을 만든다
struct obj_transform_net
{
    float m_x, m_y, m_z;
    float m_xx, m_xy, m_xz;
    float m_zx, m_zy, m_zz;
};

// ---------------------------------------------------------------- 서버 -> 클라
// 시설 생성 (접속 시 목록 전송, 제작 완료 시 방송)
// 순서: 부모(거주지, 플랫폼)를 자식(장착된 모듈)보다 항상 먼저 보낸다
//       (서버 시설 목록은 순서가 없는 자료형이라 서버가 정렬해서 보낼 것)
struct sc_packet_object_add : PACKET_HEADER
{
    int               m_id;
    unsigned char      m_obj_type;      // OBJECT_TYPE
    int               m_holder;    // 잡고 있는 플레이어 id, 없으면 NO_HOLDER
    int               m_parent;    // NO_PARENT면 땅, 아니면 부모 플랫폼 id        [11/26 추가]
    unsigned char     m_slot;      // 부모 플랫폼의 슬롯 번호 (m_parent가 NO_PARENT면 무시) [11/26 추가]
    obj_transform_net m_t;         // 장착돼 있어도 월드 위치를 그대로 보낸다
};

// 시설 위치 변경 (끄는 중이면 holder = 끄는 사람, 놓아서 확정되면 NO_HOLDER)
// 클라는 holder가 자기 자신이면 무시한다
// 플랫폼이 옮겨지면 장착된 모듈은 따로 move를 보내지 않는다 -> 클라가 부모를 따라 움직인다
struct sc_packet_object_move : PACKET_HEADER
{
    int               m_id;
    int               m_holder;
    obj_transform_net m_t;
};

// 시설 제거 (나중에 해체 기능용)
struct sc_packet_object_remove : PACKET_HEADER
{
    int m_id;
};

// 잡은 사람 변경
// - 잡기 성공: 모두에게 holder = 잡은 사람
// - 잡기 실패: 요청자에게만 holder = 현재 잡고 있는 사람
// - 놓기 / 잡은 사람 접속 끊김: 모두에게 holder = NO_HOLDER
// - 거주지는 항상 실패
struct sc_packet_object_hold : PACKET_HEADER
{
    int m_id;
    int m_holder;
};

// 제작 요청의 결과 (요청한 사람에게만)
// CRAFT_OK = 시작됨. 진행/완성은 sc_packet_process_state (ProtocolPower.h)
struct sc_packet_craft_result : PACKET_HEADER
{
    unsigned char m_recipe;
    unsigned char m_result;        // CRAFT_RESULT
    int           m_object_id;     // 제작을 시작한 시설 id (가방이면 BACKPACK_STATION_ID), 실패 시 -1
};

// ---------------------------------------------------------------- 클라 -> 서버
// 제작 시작 (레시피 창의 초록 [제작] 버튼)
// 프린터: 넣는 칸의 재료가 레시피와 정확히 같아야 시작. 시작하면 넣는 칸이 잠긴다
// 가방:   m_printer_id = BACKPACK_STATION_ID. 재료는 가방에서 바로 빠진다
struct cs_packet_craft : PACKET_HEADER
{
    int           m_printer_id;    // 상호작용한 시설 id 또는 BACKPACK_STATION_ID
    unsigned char m_recipe;
};

// 제작 취소 (레시피 창의 빨간 [취소] 버튼) — 프린터만. 넣은 재료는 전부 넣는 칸에 그대로 돌아온다(잠금 해제)
// 용광로는 취소가 없다
struct cs_packet_craft_cancel : PACKET_HEADER   // 3 + 4바이트
{
    int m_printer_id;
};

// 잡기 요청
struct cs_packet_object_grab : PACKET_HEADER
{
    int m_id;
};

// 끄는 중 위치(OBJECT_DRAG_INTERVAL마다) / 놓기(m_release = 1)
// 위치는 원하는 지점, 방향은 앞쪽 벡터
// 서버: 플레이어에서 OBJECT_MOVE_RANGE_CM(15m)을 넘으면 15m 지점으로 당긴다
//       끄는 중이면 다른 사람에게 전달
//       놓기:
//         m_attach_parent == NO_PARENT -> 땅에 맞춰 확정 후 object_move -> object_hold 순서로 방송
//         그 외 -> 장착 검사 (ProtocolPower.h MOUNT_RESULT)
//                  성공: module_attach -> object_hold 방송, 요청자에게 mount_result(OK)
//                  실패: 마지막 위치 땅에 놓고 object_move -> object_hold 방송, 요청자에게 mount_result(실패 이유)
//       플랫폼에 장착된 모듈을 잡으면 서버가 자동으로 떼고 module_attach(parent = NO_PARENT)를 방송
// 클라: 같은 15m 제한을 직접 적용한다 (끄는 본인에게는 서버가 당긴 위치가 오지 않으므로)
struct cs_packet_object_drag : PACKET_HEADER    // 3 + 4 + 12 + 12 + 1 + 4 + 1 = 37바이트
{
    int           m_id;
    float         m_x, m_y, m_z;
    float         m_fx, m_fy, m_fz;     // 앞쪽 방향
    unsigned char m_release;            // 0 = 끄는 중, 1 = 놓기
    int           m_attach_parent;      // release = 1일 때만 사용. NO_PARENT = 땅에 놓기   [11/26 추가]
    unsigned char m_attach_slot;        // 장착할 슬롯 번호                                 [11/26 추가]
};

#pragma pack(pop)
