// 플랫폼 장착 / 케이블 / 전력 / 시간 걸리는 제작·발전·제련 — Protocol.h 맨 아래, ProtocolCraft.h 다음에 include
// 서버와 클라가 같이 쓰므로 언리얼 타입을 쓰지 말 것
// 수치는 아스트로니어(나무위키 ASTRONEER/정보/모듈 3장 "동력", 플랫폼 문서) 기준
#pragma once

// ================================================================ 결과 / 상태
enum MOUNT_RESULT : unsigned char
{
    MOUNT_OK = 0,
    MOUNT_BAD_OBJECT,          // 없는 시설
    MOUNT_NOT_MODULE,          // 장착할 수 없는 시설 (거주지, 플랫폼)
    MOUNT_NOT_PLATFORM,        // 대상이 슬롯을 가진 시설이 아님
    MOUNT_BAD_SLOT,            // 없는 슬롯 번호
    MOUNT_WRONG_TIER,          // 슬롯 크기(티어)와 모듈 크기가 다름        [11/26 추가]
    MOUNT_SLOT_TAKEN,          // 이미 다른 모듈이 있음
    MOUNT_BAD_PORT,            // 없는 포트 / 지금 쓸 수 없는 포트 (플랫폼에 장착된 T1 모듈의 포트)
    MOUNT_PORT_TAKEN,          // 이미 케이블이 꽂힘
    MOUNT_SAME_OBJECT,         // 케이블 양 끝이 같은 시설
    MOUNT_TOO_FAR,             // 장착: 슬롯에서 ATTACH_RANGE_CM 밖 / 케이블: CABLE_RANGE_CM 초과
    MOUNT_NOT_ACTIVE,          // 누가 잡고 있음
    MOUNT_ALREADY_HOLDING,     // 이미 다른 것(시설 또는 케이블)을 잡고 있음
};

enum POWER_STATE : unsigned char
{
    PWR_NONE = 0,              // 전력과 무관한 시설 (플랫폼 등)
    PWR_OFF,                   // 공급 0 -> 정지 (진행 상황은 유지)
    PWR_LOW,                   // 부족 -> 비율만큼 느리게
    PWR_ON,                    // 충분 (비율 1. 남아도 1을 넘지 않음)
};

// 시간이 걸리는 일(프린터 제작 / 가방 제작 / 발전기 연소 / 용광로 제련)의 상태
enum PROCESS_STATE : unsigned char
{
    PROC_IDLE = 0,             // 아무것도 안 함
    PROC_RUNNING,              // 진행 중 (속도 = 시설 소비/생산율 x 전력 비율)
    PROC_PAUSED,               // 전력 0이라 멈춤. 전력이 들어오면 멈춘 지점부터 이어짐
    PROC_BLOCKED,              // 결과를 둘 곳이 없어 멈춤 (용광로 완성 칸이 차 있음 등)
};

// ================================================================ 상수
constexpr float POWER_TICK           = 0.5f;    // 서버 전력 계산 주기(초)
constexpr float POWER_RATIO_SEND_STEP = 0.05f;  // 전력 비율이 "마지막으로 보낸 값"보다 이만큼 이상 달라졌을 때만 power_state 전송
                                                // (직전 틱 값과 비교하면 조금씩 변할 때 영원히 안 보내진다). 상태(PWR_*)가 바뀌면 항상 전송
constexpr float CABLE_RANGE_CM       = 500.f;   // 케이블 최대 길이 (양 끝 "포트" 월드 위치 사이 거리). 옮겨서 넘으면 끊긴다
constexpr float CABLE_DRAG_INTERVAL  = 0.1f;
constexpr float ATTACH_RANGE_CM      = 300.f;   // 놓은 위치와 슬롯 사이 허용 거리
constexpr float AUTO_ATTACH_RANGE_CM = 1000.f;  // 제작 완료 시 자동 장착할 빈 슬롯을 찾는 거리 (프린터 기준)
constexpr int   MAX_SLOTS = 8;
constexpr int   MAX_PORTS = 8;

// 플레이어(가방) 동력
constexpr float PLAYER_POWER_MAX      = 10.f;   // 저장량 (U)
constexpr float PLAYER_POWER_IO       = 1.0f;   // 충전/방전 속도 (U/s)
constexpr float PLAYER_POWER_START    = 10.f;   // [임시값] 시작 동력
constexpr float HABITAT_CHARGE_RANGE_CM = 1500.f; // [임시값] 거주지 중심에서 이 거리 안이면 충전
constexpr float BACKPACK_CRAFT_RATE   = 0.625f; // 가방 제작 소비율 (U/s)
constexpr float BACKPACK_CRAFT_ENERGY = 2.5f;   // 가방 제작 1회 에너지 (U) -> 4초

// ================================================================ 시설 사양 표 (인덱스 = OBJECT_TYPE)
// 위치는 시설 로컬 좌표(cm). 기준점 = 바닥 중앙, X = 앞, Y = 오른쪽, Z = 위 (언리얼 기준)
// [클라 담당 확인] 슬롯 위치는 12/02 임시값(메시 측정 전). 포트 위치는 0 = 아직 안 채움
//                 소형 플랫폼 1칸 / 중형 플랫폼 A 2칸 / 거주지 2칸 (칸은 전부 T1 크기) [12/02 클라]
//                 메시를 고치면 이 표도 같이 고칠 것
struct SlotDef
{
    unsigned char tier;        // 1 ~ 4. 같은 티어 모듈만 장착 가능
    float x, y, z;
};

struct PortDef
{
    float x, y, z;
};

struct ObjectSpec
{
    float          produce;          // U/s (발전기는 연료가 탈 때만)
    float          consume;          // U/s (진행 중일 때만)
    float          unit_energy;      // 프린터: 재료 1개당 U. 그 외 0
    unsigned char  tier;             // 모듈 크기 1 ~ 4. 0 = 장착할 수 없는 시설 (거주지, 플랫폼)
    unsigned char  fixed;            // 1 = 잡을 수 없음 (거주지)
    unsigned char  in_slots;         // 넣는 칸 수 (CONT_OBJECT_IN)
    unsigned char  out_slots;        // 완성 칸 수 (CONT_OBJECT_OUT)
    unsigned char  ports_ground_only;// 1 = 땅에 혼자 놓였을 때만 포트 사용 (T1 모듈. 땅에 놓으면 받침대와 플러그 2개가 생기는 아스트로니어 방식)
                                     //     플랫폼·거주지 슬롯에 장착하면 꽂혀 있던 케이블은 끊긴다
    unsigned char  num_slots;
    SlotDef        slots[MAX_SLOTS];
    unsigned char  num_ports;
    PortDef        ports[MAX_PORTS];
};

constexpr ObjectSpec OBJECT_SPECS[] =
{
    // produce consume unit   tier fixed in out gnd  slots                 ports
    /* SMALL_PRINTER     */ { 0.f, 1.0f, 6.67f, 1, 0, PRINTER_INPUT_SLOTS, 0, 1, 0, {},                 2, { {0,0,0}, {0,0,0} } },
    /* SMALL_GENERATOR   */ { 2.f, 0.f,  0.f,   1, 0, 1,                   0, 1, 0, {},                 2, { {0,0,0}, {0,0,0} } },
    /* MEDIUM_PRINTER    */ { 0.f, 2.0f, 20.f,  2, 0, PRINTER_INPUT_SLOTS, 0, 0, 0, {},                 0, {} },
    /* HABITAT           */ { 2.f, 0.f,  0.f,   0, 1, 0,                   0, 0, 2, { {1, 0,-120,100}, {1, 0,120,100} }, 4, { {0,0,0}, {0,0,0}, {0,0,0}, {0,0,0} } },
    /* MEDIUM_PLATFORM_A */ { 0.f, 0.f,  0.f,   0, 0, 0,                   0, 0, 2, { {1, 0,-60,40}, {1, 0,60,40} }, 4, { {0,0,0}, {0,0,0}, {0,0,0}, {0,0,0} } },
    /* LARGE_PLATFORM_A  */ { 0.f, 0.f,  0.f,   0, 0, 0,                   0, 0, 1, { {3, 0,0,40} },    4, { {0,0,0}, {0,0,0}, {0,0,0}, {0,0,0} } },
    /* SMELTING_FURNACE  */ { 0.f, 5.0f, 0.f,   3, 0, 1,                   1, 0, 0, {},                 0, {} },
    /* SMALL_PLATFORM    */ { 0.f, 0.f,  0.f,   0, 0, 0,                   0, 0, 1, { {1, 0,0,40} },    2, { {0,0,0}, {0,0,0} } },
};
static_assert(sizeof(OBJECT_SPECS) / sizeof(OBJECT_SPECS[0]) == OBJ_COUNT, "OBJECT_SPECS 개수 확인");

// ================================================================ 장착 규칙 (서버·클라 공용) [12/02]
// 플랫폼 칸은 소형(T1) 크기 칸들로 이루어진다 (대형 플랫폼만 T3 전용 칸)
//   소형 모듈(T1): T1 칸 1개
//   중형 모듈(T2): 이어진 T1 칸 2개 (중형 플랫폼 A의 0번부터 -> 두 칸 다 씀)
//   대형 모듈(T3): T3 칸 1개
// 장착 정보의 슬롯 번호 = 차지하는 첫 칸. 위치 = 차지하는 칸들의 가운데
constexpr int module_slot_count(unsigned char tier) { return tier == 2 ? 2 : 1; }
constexpr unsigned char module_slot_tier(unsigned char tier) { return tier == 3 ? 3 : 1; }

// slot번 칸부터 이 모듈이 들어갈 칸 모양인지 (비어 있는지는 따로 검사)
constexpr bool slots_fit(const ObjectSpec& ps, int slot, unsigned char tier)
{
    if (tier == 0) return false;
    const int n = module_slot_count(tier);
    if (slot < 0 || slot + n > ps.num_slots) return false;
    for (int i = 0; i < n; ++i)
        if (ps.slots[slot + i].tier != module_slot_tier(tier)) return false;
    return true;
}

// 모듈이 놓이는 로컬 위치 (차지하는 칸들의 평균)
inline void module_slot_local(const ObjectSpec& ps, int slot, unsigned char tier, float& x, float& y, float& z)
{
    const int n = module_slot_count(tier);
    x = y = z = 0.f;
    for (int i = 0; i < n && slot + i < ps.num_slots; ++i)
    {
        x += ps.slots[slot + i].x;
        y += ps.slots[slot + i].y;
        z += ps.slots[slot + i].z;
    }
    x /= n; y /= n; z /= n;
}

// ================================================================ 제련 표 (용해 용광로)
// 넣는 칸 1개 -> 완성 칸 1개. 완성 칸이 비어 있어야 진행 (차 있으면 PROC_BLOCKED)
// 넣은 재료는 뺄 수 없고 취소도 없다. 새 광석은 표에 한 줄 추가
struct SmeltRecipe
{
    unsigned char input;       // ITEM_TYPE
    unsigned char output;      // ITEM_TYPE
    float         energy;      // U (5U/s x 20초 = 100U)
};

constexpr SmeltRecipe SMELT_RECIPES[] =
{
    { ITEM_ORGANIC, ITEM_CARBON, 100.f },
};
constexpr int SMELT_RECIPE_COUNT = static_cast<int>(sizeof(SMELT_RECIPES) / sizeof(SMELT_RECIPES[0]));

// ================================================================ 연료 표 (소형 발전기)
// 넣는 칸 1개. 넣으면 바로 타기 시작하고 뺄 수 없다. 다 타면 사라짐
struct FuelDef
{
    unsigned char item;        // ITEM_TYPE
    float         energy;      // 연료 1개가 내는 총 U (유기물: 2U/s x 120초 = 240U)
};

constexpr FuelDef FUELS[] =
{
    { ITEM_ORGANIC, 240.f },
};
constexpr int FUEL_COUNT = static_cast<int>(sizeof(FUELS) / sizeof(FUELS[0]));

#pragma pack(push, 1)
// ================================================================ 모듈 장착
// 장착 요청은 cs_packet_object_drag(놓기)에 실려 온다 (ProtocolCraft.h). 떼기는 object_grab 시 서버가 자동 처리
// 제작 완료 시 AUTO_ATTACH_RANGE_CM 안에 티어가 맞는 빈 슬롯이 있으면 자동 장착 (가장 가까운 것)
struct sc_packet_module_attach : PACKET_HEADER  // 3 + 9바이트. 모두에게
{
    int           m_module;
    int           m_platform;  // NO_PARENT면 떨어짐
    unsigned char m_slot;
};

// ================================================================ 케이블
// grab: 빈 포트면 새 케이블(원점 = 이 포트), 꽂힌 끝이면 뽑아서 잡기(원점 = 반대쪽)
struct cs_packet_cable_grab : PACKET_HEADER     // 3 + 5바이트
{
    int           m_obj;
    unsigned char m_port;
};

struct cs_packet_cable_drag : PACKET_HEADER     // 3 + 12바이트
{
    float m_x, m_y, m_z;
};

struct cs_packet_cable_release : PACKET_HEADER  // 3 + 5바이트
{
    int           m_target;    // NO_PARENT면 취소(케이블 삭제)
    unsigned char m_port;
};

// 잡힌 케이블은 원점으로 식별
struct sc_packet_cable_hold : PACKET_HEADER     // 3 + 9바이트
{
    int           m_origin;
    unsigned char m_origin_port;
    int           m_holder;    // NO_HOLDER = 해제
};

struct sc_packet_cable_drag : PACKET_HEADER     // 3 + 17바이트. 잡은 사람 제외
{
    int           m_origin;
    unsigned char m_origin_port;
    float         m_x, m_y, m_z;
};

// 케이블 생성/삭제 (접속 시 목록 전송에도 사용. 시설 목록(object_add)을 다 보낸 뒤에 보낸다)
// 삭제되는 경우: 취소, 뽑기, 시설을 옮겨 CABLE_RANGE_CM 초과, T1 모듈이 플랫폼·거주지 슬롯에 장착됨
// 서버 시작 시: 거주지 + 소형 프린터(땅) + 둘 사이 케이블 1개를 미리 만들어 둔다 (첫 제작부터 전력이 들어오게)
struct sc_packet_cable : PACKET_HEADER          // 3 + 11바이트
{
    int           m_a;
    unsigned char m_a_port;
    int           m_b;
    unsigned char m_b_port;
    unsigned char m_add;       // 1 = 생성, 0 = 삭제
};

// ================================================================ 결과 / 전력 / 진행
struct sc_packet_mount_result : PACKET_HEADER   // 3 + 1바이트. 요청자에게만
{
    unsigned char m_result;    // MOUNT_RESULT
};

// 전력망에 속한 시설의 전력 상태. 바뀔 때만 (비율은 POWER_RATIO_SEND_STEP 이상 바뀔 때)
// 같은 플랫폼에 장착된 모듈, 케이블로 이어진 시설은 하나의 전력망
// 비율 = min(1, 생산 합 / 소비 합)
struct sc_packet_power_state : PACKET_HEADER    // 3 + 9바이트. 모두에게
{
    int           m_id;
    unsigned char m_state;     // POWER_STATE
    float         m_ratio;     // 0 ~ 1
};

// 시간 걸리는 일의 진행 상황. 시작 / 상태 변경 / 완료 / 취소 때만 보낸다
// 클라는 그 사이를 직접 채운다
//   프린터: m_detail = 레시피 번호, m_total = 재료 총 개수 x unit_energy, 속도 = consume x 전력 비율
//           완료 시 결과는 근처 빈 슬롯에 자동 장착, 없으면 프린터 옆 땅에 강제로 놓는다
//           (땅을 못 찾아도 프린터 옆 위치에 그대로 놓음. 완료가 막히는 일은 없다)
//   가방:   m_id = BACKPACK_STATION_ID (본인에게만), m_detail = 레시피 번호, m_total = BACKPACK_CRAFT_ENERGY,
//           속도 = BACKPACK_CRAFT_RATE (가방 동력이 0이면 PROC_PAUSED)
//   발전기: m_detail = 연료 아이템, m_done = 지금까지 낸 U, m_total = 연료 energy,
//           속도 = produce 고정 (전력 비율과 무관. 쓰는 곳이 없어도 2U/s로 120초 동안 탄다)
//   용광로: m_detail = 넣은 아이템, m_total = 제련 energy, 속도 = consume x 전력 비율
// 완료 시: 프린터는 넣는 칸이 비고 결과가 생김(object_add 또는 가방 slot), 용광로는 완성 칸 slot 패킷이 온다
struct sc_packet_process_state : PACKET_HEADER  // 3 + 4 + 1 + 1 + 4 + 4 = 17바이트. 모두에게 (가방 제작은 본인에게만)
{
    int           m_id;        // 시설 id 또는 BACKPACK_STATION_ID
    unsigned char m_state;     // PROCESS_STATE
    unsigned char m_detail;
    float         m_done;      // 지금까지 채운 U
    float         m_total;     // 완료에 필요한 U
};

// 가방 동력 (본인에게만). 충전/방전이 시작·멈출 때만 보낸다. 클라는 m_rate로 직접 채운다
// 충전: 거주지 HABITAT_CHARGE_RANGE_CM 안 (테더·백팩 발전 모듈은 나중에 추가)
struct sc_packet_player_power : PACKET_HEADER   // 3 + 8바이트
{
    float m_power;             // 0 ~ PLAYER_POWER_MAX
    float m_rate;              // U/s. 충전 +, 가방 제작 중 -, 0이면 변화 없음
};
#pragma pack(pop)
