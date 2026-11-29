#include "Module.h"
#include "Network.h"
#include "Player.h"
#include "Terrain.h"

// pos 근처 땅에 시설 하나를 놓고 id를 돌려준다. 땅을 못 찾으면 -1
// forward: 원하는 앞 방향 (대충이어도 됨. 땅과 나란하게 서버가 고친다)
// 반드시 g_object_lock을 잡은 상태에서 부를 것
static int place_object(unsigned char type, V3 pos, V3 forward)
{
    if (!snap_to_ground(pos.x, pos.y, pos.z)) return -1;

    OBJECT o;
    o.m_id = g_next_object_id++;
    o.m_type = type;
    o.m_pos = pos;
    o.m_z = normalize(pos);             // 위 = 행성 바깥 방향
    V3 x = forward - o.m_z * dot(forward, o.m_z);               // 앞에서 '위' 성분을 빼고 땅과 나란하게
    if (dot(x, x) < 1e-6f) { V3 t2; tangent_basis(o.m_z, x, t2); }      // 앞이 거의 위를 향하면 아무 방향으로
    o.m_x = normalize(x);

    g_objects[o.m_id] = o;
    printf("[object] 시설 %d 생성 (type=%d)\n", o.m_id, type);
    return o.m_id;
}

// 서버의 시설 위치/방향을 패킷용 모양으로 바꾼다
static obj_transform_net to_transform_net(const OBJECT& o)
{
    obj_transform_net t;
    t.m_x = o.m_pos.x;  t.m_y = o.m_pos.y;  t.m_z = o.m_pos.z;      // 바닥 중앙
    t.m_xx = o.m_x.x;   t.m_xy = o.m_x.y;   t.m_xz = o.m_x.z;       // 앞
    t.m_zx = o.m_z.x;   t.m_zy = o.m_z.y;   t.m_zz = o.m_z.z;       // 위
    return t;
}

// 시설 하나의 생성 패킷을 만든다 (접속 시 목록, 제작 완료 방송에 같이 사용)
static sc_packet_object_add make_object_add(const OBJECT& o)
{
    sc_packet_object_add oa{};
    oa.m_size = sizeof(oa);
    oa.m_type = PKT_S2C_OBJECT_ADD;
    oa.m_id = o.m_id;
    oa.m_obj_type = o.m_type;
    oa.m_holder = o.m_holder;
    oa.m_t = to_transform_net(o);
    oa.m_parent = o.m_parent;           // 안 넣으면 oa{} 때문에 0이 나감 -> 클라가 "0번 시설에 장착됨"으로 오해
    oa.m_slot = o.m_slot;
    return oa;
}

// 제작 결과를 요청한 사람에게만 보낸다
static void send_craft_result(SESSION* s, unsigned char recipe, unsigned char result, int object_id)
{
    sc_packet_craft_result cr{};
    cr.m_size = sizeof(cr);
    cr.m_type = PKT_S2C_CRAFT_RESULT;
    cr.m_recipe = recipe;
    cr.m_result = result;
    cr.m_object_id = object_id;
    send_packet(s, &cr, sizeof(cr));

    printf("[craft] client %d 레시피 %d 결과=%d (시설 %d)\n", s->m_id, recipe, result, object_id);
    fflush(stdout);
}

// 제작 요청: 검사 -> 시설 생성 -> 재료 차감 -> 모두에게 생성 방송 -> 요청자에게 결과
// 잠금 순서: 플레이어 잠금 -> 시설 잠금 (항상 이 순서로. 반대로 잡는 곳이 생기면 데드락)
void handle_craft(SESSION* p, const cs_packet_craft* pkt)
{
    const unsigned char r = pkt->m_recipe;
    if (r >= RECIPE_COUNT) { send_craft_result(p, r, CRAFT_BAD_RECIPE, -1); return; }
    const Recipe& rec = RECIPES[r];

    // 결과가 아이템인 레시피(소형 용기 5, 6번)는 인벤토리 24칸 작업 전까지 거절
    // 안 막으면 아이템 번호 6(소형 용기)이 시설 번호 6(용해 용광로)으로 만들어진다
    if (rec.output_kind == OUT_ITEM) { send_craft_result(p, r, CRAFT_BAD_RECIPE, -1); return; }

    std::lock_guard<std::mutex> pl(g_player_lock);
    std::lock_guard<std::mutex> ol(g_object_lock);

    // 시설 검사
    auto it = g_objects.find(pkt->m_printer_id);
    if (it == g_objects.end()) { send_craft_result(p, r, CRAFT_BAD_PRINTER, -1);   return; }
    const OBJECT printer = it->second;       // 복사해 둠 (아래 place_object가 g_objects에 추가하면 it가 무효가 될 수 있음)
    if (rec.station != printer.m_type) { send_craft_result(p, r, CRAFT_WRONG_STATION, -1); return; }
    if (printer.m_holder != NO_HOLDER) { send_craft_result(p, r, CRAFT_NOT_ACTIVE, -1);    return; }

    // 거리 검사 (플레이어 <-> 시설)
    const V3 d = V3{ p->m_x, p->m_y, p->m_z } - printer.m_pos;
    if (dot(d, d) > INTERACT_RANGE_CM * INTERACT_RANGE_CM) { send_craft_result(p, r, CRAFT_TOO_FAR, -1); return; }

    // 재료 검사 (아직 빼지 않음)
    for (int i = 0; i < rec.num_inputs; ++i)
    {
        if (p->m_inventory[rec.inputs[i].item] < rec.inputs[i].count)
        {
            send_craft_result(p, r, CRAFT_NO_MATERIAL, -1);
            return;
        }
    }

    // 시설 생성: 프린터 왼쪽 CRAFT_SPAWN_DIST_CM, 프린터와 같은 방향을 보게
    const V3 left = cross(printer.m_x, printer.m_z);      // 언리얼 기준 Z x X = 오른쪽 -> 순서를 바꾸면 왼쪽
    const int new_id = place_object(rec.output, printer.m_pos + left * CRAFT_SPAWN_DIST_CM, printer.m_x);
    if (new_id < 0) { send_craft_result(p, r, CRAFT_NO_SPACE, -1); return; }

    // 재료 차감 (생성이 성공한 뒤에만)
    for (int i = 0; i < rec.num_inputs; ++i)
        change_item(p, rec.inputs[i].item, -static_cast<int>(rec.inputs[i].count));

    // 모두에게 생성 방송 (본인 포함), 요청자에게 결과
    const sc_packet_object_add oa = make_object_add(g_objects[new_id]);
    for (auto& [id, session] : g_players) send_packet(&session, &oa, sizeof(oa));
    send_craft_result(p, r, CRAFT_OK, new_id);
}

// 서버 시작 시 미리 놓는 시설 (소형 프린터 1대)
void spawn_initial_objects()
{
    const V3 spawn = { PLAYER_SPAWN_X, PLAYER_SPAWN_Y, PLAYER_SPAWN_Z };
    V3 side, t2;
    tangent_basis(normalize(spawn), side, t2);

    std::lock_guard<std::mutex> lk(g_object_lock);
    place_object(OBJ_SMALL_PRINTER, spawn + side * START_PRINTER_DIST_CM, side * -1.f);         // 시작 위치를 바라보게
}

// 접속한 클라에게 모든 시설(위치/방향/잡은 사람)을 보낸다
void send_object_list(SESSION* s)
{
    std::lock_guard<std::mutex> lock(g_object_lock);
    for (const auto& [id, o] : g_objects)
    {
        sc_packet_object_add oa = make_object_add(o);
        send_packet(s, &oa, sizeof(oa));
    }
}