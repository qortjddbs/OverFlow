// 아이템 패킷 — Protocol.h 맨 아래(PACKET_HEADER 정의 뒤)에서 include 할 것.
#pragma once

// 아이템 번호표. 패킷으로 나가는 값이라 크기(1바이트)를 명시한다.
// 새 아이템은 ITEM_COUNT 바로 위에 추가할 것 (중간에 끼우면 번호가 밀린다)
enum ITEM_TYPE : unsigned char
{
    ITEM_SOIL = 0,          // 흙 (11/26부터 칸에 직접 들어가지 않음. 소형 용기의 값으로만 존재)
    ITEM_SLIME_GEL = 1,     // 슬라임 젤 (슬라임 처치 시)
    ITEM_RESIN = 2,         // 레진
    ITEM_COMPOUND = 3,      // 화합물
    ITEM_ORGANIC = 4,       // 유기물
    ITEM_CARBON = 5,        // 탄소 (용해 용광로: 유기물 -> 탄소)          [11/26 추가]
    ITEM_SMALL_CANISTER = 6,// 소형 용기 (흙 0 ~ SOIL_CAPACITY 저장)       [11/26 추가]

    ITEM_COUNT,             // 아이템 종류 수 (배열 크기, 범위 검사용). 실제 아이템 아님
    ITEM_NONE = 255         // 빈 칸
};

// 흙: 소형 용기 하나당 0 ~ SOIL_CAPACITY. 용기가 없으면 판 흙은 버려진다 (지형 생성 불가)
// 여러 용기가 있으면 칸 번호가 앞인 용기부터 채우고, 앞인 용기부터 쓴다
constexpr int SOIL_CAPACITY = 1000;

constexpr int   MAX_DEPOSIT_PIECES = 16;          // 송이 하나의 최대 조각 수
constexpr float DEPOSIT_PIECE_BASE_SCALE = 0.4f;  // 조각 기본 배율 (메시가 약 1m라서)
constexpr int   GAUGE_MAX = 100;                  // 게이지가 이만큼 차면 자원 1개

// ---------------------------------------------------------------- 칸 (11/26 추가)
// 인벤토리를 포함해 모든 칸에는 아이템이 1개씩만 들어간다
constexpr int INVENTORY_SLOTS = 24;

// 칸이 속한 곳
enum CONTAINER_KIND : unsigned char
{
    CONT_INVENTORY = 0,     // 플레이어 가방 (id = 플레이어 id. 요청 시에는 무시, 항상 본인)
    CONT_OBJECT_IN = 1,     // 시설의 넣는 칸 (id = 시설 id) — 프린터 재료, 발전기 연료, 용광로 재료
    CONT_OBJECT_OUT = 2,    // 시설의 완성 칸 (id = 시설 id) — 용광로 결과물
    CONT_GROUND = 3,        // 땅 (옮기기 목적지로만 사용: 플레이어 앞에 떨어뜨림)
};

// 아이템 옮기기 결과 (요청자에게만)
enum MOVE_RESULT : unsigned char
{
    MOVE_OK = 0,
    MOVE_BAD_SOURCE,        // 없는 곳 / 없는 칸 번호
    MOVE_BAD_TARGET,
    MOVE_EMPTY_SOURCE,      // 옮길 칸이 비어 있음
    MOVE_TARGET_TAKEN,      // 시설 칸이 이미 차 있음 (가방끼리는 자리 바꾸기라 해당 없음)
    MOVE_LOCKED,            // 제작 중인 프린터 재료 / 용광로·발전기에 이미 넣은 재료
    MOVE_NOT_ALLOWED,       // 그 칸에 넣을 수 없는 아이템 (예: 발전기에 레진)
    MOVE_TOO_FAR,           // 시설에서 너무 멂 (INTERACT_RANGE_CM)
    MOVE_NO_SPACE,          // 가방에 빈 칸 없음 (완성 칸에서 꺼낼 때)
};

// 땅에 떨어진 자원
constexpr float GROUND_PICKUP_RANGE_CM = 150.f;   // [임시값] 이 거리 안에 오면 자동 획득 (빈 칸이 있을 때)
constexpr float GROUND_PICKUP_DELAY = 2.0f;       // 버린 본인은 이 시간(초) 동안 다시 못 줍는다 (마인크래프트 방식)
                                                  // 떨어진 자원은 시간이 지나도 사라지지 않는다
                                                  // 개수 상한·합치기 없음 (11/27 결정. 오래 플레이 시 개수를 측정해 보고 다시 검토)

#pragma pack(push, 1)

// 칸 하나의 내용
struct item_slot_net
{
    unsigned char  m_item;      // ITEM_TYPE, 빈 칸이면 ITEM_NONE
    unsigned short m_value;     // 소형 용기면 흙 양 (0 ~ SOIL_CAPACITY), 그 외 0
};

// [더 이상 사용하지 않음] 종류별 총 개수 방식. 번호(25)를 비워 두지 않으려고 구조체만 남긴다
// -> sc_packet_slot 으로 대체
struct sc_packet_item_change : PACKET_HEADER     // 3 + 9바이트
{
    unsigned char m_item;    // ITEM_TYPE
    int m_delta;
    int m_total;
};

// 서버 -> 클라: 칸 하나가 바뀌었다
// - 가방 칸: 본인에게만 / 시설 칸: 모두에게 (멀티는 전부 공용)
// - 접속 시: 내 가방 24칸 + 모든 시설 칸을 이 패킷으로 보낸다
struct sc_packet_slot : PACKET_HEADER            // 3 + 1 + 4 + 1 + 3 = 12바이트
{
    unsigned char m_kind;       // CONTAINER_KIND (GROUND 제외)
    int           m_id;         // 플레이어 id 또는 시설 id
    unsigned char m_slot;
    item_slot_net m_content;
};

// 클라 -> 서버: 아이템 하나 옮기기
// 쓰는 곳: 가방 칸끼리 자리 바꾸기, 가방 -> 시설 넣는 칸(재료/연료), 완성 칸 -> 가방, 가방 -> 땅 버리기
// 서버: 검사 후 바뀐 칸마다 sc_packet_slot 을 보내고, 요청자에게 sc_packet_move_result
struct cs_packet_item_move : PACKET_HEADER       // 3 + 12 = 15바이트
{
    unsigned char m_src_kind;
    int           m_src_id;
    unsigned char m_src_slot;
    unsigned char m_dst_kind;
    int           m_dst_id;     // CONT_GROUND면 무시
    unsigned char m_dst_slot;   // CONT_GROUND면 무시
};

struct sc_packet_move_result : PACKET_HEADER     // 3 + 1바이트
{
    unsigned char m_result;     // MOVE_RESULT
};

// 서버 -> 모두: 땅에 자원이 생김 (가방이 꽉 찬 채 채집 / 버리기 / 접속 시 목록)
struct sc_packet_ground_item_add : PACKET_HEADER // 3 + 4 + 3 + 12 = 22바이트
{
    int           m_id;
    item_slot_net m_content;    // 흙이 든 용기를 버리면 흙 양이 그대로 유지된다
    float         m_x, m_y, m_z;// 바닥 위치. 밑의 땅을 파면 서버가 다시 바닥에 맞춰 이 패킷을 같은 id로 다시 보낸다
};

// 서버 -> 모두: 땅의 자원이 사라짐
struct sc_packet_ground_item_remove : PACKET_HEADER  // 3 + 8바이트
{
    int m_id;
    int m_picker;               // 주운 플레이어 id (날아가는 연출용)
};

// ---------------------------------------------------------------- 자원 채집 (기존)
// 조각 하나 (48바이트)
struct deposit_piece_net
{
    float m_x, m_y, m_z;       // 피벗(바닥 중앙) 위치
    float m_xx, m_xy, m_xz;    // 조각의 로컬 X축 방향
    float m_zx, m_zy, m_zz;    // 조각의 로컬 Z축(위) 방향
    float m_sx, m_sy, m_sz;    // 축별 배율 (기본 배율 제외)
};

// 서버 -> 클라: 송이 생성 (접속 시 목록 전송에도 사용)
struct sc_packet_deposit_add : PACKET_HEADER        // 3 + 4 + 1 + 1 + 2 + 48 x 16 = 779 바이트 (현재)
{
    int                m_id;
    unsigned char      m_item;         // ITEM_TYPE (레진 / 화합물 / 유기물)
    unsigned char      m_count;        // 조각 수
    unsigned short     m_alive_mask;   // 남아 있는 조각 (i번째 비트 = i번 조각)
    deposit_piece_net  m_pieces[MAX_DEPOSIT_PIECES];
};

// 서버 -> 클라: 조각 하나가 빨려 들어감
struct sc_packet_piece_absorb : PACKET_HEADER
{
    int           m_deposit_id;
    unsigned char m_piece;       // 조각 번호
    int           m_player_id;   // 빨아들인 플레이어 (파편이 날아갈 방향)
};

// 서버 -> 클라(본인): 게이지 값
// 게이지가 차서 자원 1개가 생길 때 가방에 빈 칸이 없으면 플레이어 발밑에 떨어진다 (ground_item_add)
struct sc_packet_gauge : PACKET_HEADER
{
    unsigned char m_item;
    int           m_value;       // 0 ~ GAUGE_MAX
};
#pragma pack(pop)
