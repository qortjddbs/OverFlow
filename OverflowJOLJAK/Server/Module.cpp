#include "Module.h"
#include "Network.h"
#include "Player.h"
#include "Terrain.h"

// 위치와 원하는 앞 방향으로 시설의 자세를 정한다
// 위 = 그 자리에서 행성 바깥 방향, 앞 = forward를 땅과 나란하게 고친 것
static void set_pose(OBJECT& o, V3 pos, V3 forward)
{
    o.m_pos = pos;
    o.m_z = normalize(pos);                                         // 위 = 행성 바깥 방향
    V3 x = forward - o.m_z * dot(forward, o.m_z);                   // 앞에서 '위' 성분을 빼고 땅과 나란하게
    if (dot(x, x) < 1e-6f) { V3 t2; tangent_basis(o.m_z, x, t2); }  // 앞이 거의 위를 향하면 아무 방향으로
    o.m_x = normalize(x);
}

// pos 근처 땅에 시설 하나를 놓고 id를 돌려준다. 땅을 못 찾으면 -1
// forward: 원하는 앞 방향 (대충이어도 됨. 땅과 나란하게 서버가 고친다)
// 반드시 g_object_lock을 잡은 상태에서 부를 것
static int place_object(unsigned char type, V3 pos, V3 forward)
{
    if (!snap_to_ground(pos.x, pos.y, pos.z)) return -1;

    OBJECT o;
    o.m_id = g_next_object_id++;
    o.m_type = type;
    set_pose(o, pos, forward);      // 원래 있던 m_pos, m_z, m_x 계산 4줄을 이 한 줄로 바꿈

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

// 잡은 사람 패킷 만들기. 플레이어 잠금 필요
static sc_packet_object_hold make_hold(int id, int holder)
{
    sc_packet_object_hold h{};
    h.m_size = sizeof(h);
    h.m_type = PKT_S2C_OBJECT_HOLD;
    h.m_id = id;
    h.m_holder = holder;
    return h;
}

// 잡은 사람 변경을 모두에게 (skip_id는 빼고). 플레이어 잠금 필요
static void broadcast_hold(int id, int holder, int skip_id = -1)
{
    const sc_packet_object_hold h = make_hold(id, holder);
    for (auto& [pid, s] : g_players)
        if (pid != skip_id) send_packet(&s, &h, sizeof(h));
}

// 시설 위치를 모두에게 (skip_id는 빼고). holder는 시설의 현재 값. 플레이어 잠금 필요
static void broadcast_move(const OBJECT& o, int skip_id = -1)
{
    sc_packet_object_move m{};
    m.m_size = sizeof(m);
    m.m_type = PKT_S2C_OBJECT_MOVE;
    m.m_id = o.m_id;
    m.m_holder = o.m_holder;
    m.m_t = to_transform_net(o);
    for (auto& [pid, s] : g_players)
        if (pid != skip_id) send_packet(&s, &m, sizeof(m));
}

// 부모(플랫폼, 거주지)의 slot번 슬롯이 월드에서 어디인지
static V3 slot_world_pos(const OBJECT& parent, int slot)
{
    const SlotDef& s = OBJECT_SPECS[parent.m_type].slots[slot];
    const V3 right = cross(parent.m_z, parent.m_x);     // 언리얼 기준 Z x X = 오른쪽
    return parent.m_pos + parent.m_x * s.x + right * s.y + parent.m_z * s.z;
}

static bool slot_taken(int parent_id, unsigned char slot)
{
    for (const auto& [id, o] : g_objects)
        if (o.m_parent == parent_id && o.m_slot == slot) return true;
    return false;
}

// 슬롯에 꽂는다 (검사는 부르는 쪽에서). 위치와 방향은 부모를 따른다
static void mount_to(OBJECT& o, const OBJECT& parent, unsigned char slot)
{
    o.m_parent = parent.m_id;
    o.m_slot = slot;
    o.m_pos = slot_world_pos(parent, slot);
    o.m_x = parent.m_x;
    o.m_z = parent.m_z;
}

// 부모가 움직이면 꽂힌 모듈들의 서버 위치도 따라 옮긴다 (클라에는 따로 안 보냄)
static void move_children(const OBJECT& parent)
{
    for (auto& [id, c] : g_objects)
        if (c.m_parent == parent.m_id) mount_to(c, parent, c.m_slot);
}

// 장착 검사 후 통과하면 꽂는다
static unsigned char try_mount(OBJECT& o, int parent_id, unsigned char slot, V3 drop_pos)
{
    if (parent_id == o.m_id) return MOUNT_SAME_OBJECT;

    auto it = g_objects.find(parent_id);
    if (it == g_objects.end()) return MOUNT_BAD_OBJECT;
    const OBJECT& parent = it->second;

    const ObjectSpec& ms = OBJECT_SPECS[o.m_type];
    const ObjectSpec& ps = OBJECT_SPECS[parent.m_type];
    if (ms.tier == 0)                   return MOUNT_NOT_MODULE;
    if (ps.num_slots == 0)              return MOUNT_NOT_PLATFORM;
    if (slot >= ps.num_slots)           return MOUNT_BAD_SLOT;
    if (ps.slots[slot].tier != ms.tier) return MOUNT_WRONG_TIER;
    if (parent.m_holder != NO_HOLDER)   return MOUNT_NOT_ACTIVE;
    if (slot_taken(parent.m_id, slot))  return MOUNT_SLOT_TAKEN;

    const V3 d = slot_world_pos(parent, slot) - drop_pos;
    if (dot(d, d) > ATTACH_RANGE_CM * ATTACH_RANGE_CM) return MOUNT_TOO_FAR;

    mount_to(o, parent, slot);
    return MOUNT_OK;
}

// center에서 range 안, 티어가 맞는 가장 가까운 빈 슬롯
static bool find_free_slot(unsigned char tier, V3 center, float range, int& out_parent, unsigned char& out_slot)
{
    float best = range * range;
    bool found = false;
    for (const auto& [id, parent] : g_objects)
    {
        if (parent.m_holder != NO_HOLDER) continue;
        const ObjectSpec& ps = OBJECT_SPECS[parent.m_type];
        for (unsigned char s = 0; s < ps.num_slots; ++s)
        {
            if (ps.slots[s].tier != tier || slot_taken(id, s)) continue;
            const V3 d = slot_world_pos(parent, s) - center;
            if (dot(d, d) <= best)
            {
                best = dot(d, d);
                out_parent = id;
                out_slot = s;
                found = true;
            }
        }
    }
    return found;
}

static void broadcast_attach(const OBJECT& o)
{
    sc_packet_module_attach a{};
    a.m_size = sizeof(a);
    a.m_type = PKT_S2C_MODULE_ATTACH;
    a.m_module = o.m_id;
    a.m_platform = o.m_parent;
    a.m_slot = o.m_slot;
    for (auto& [pid, s] : g_players) send_packet(&s, &a, sizeof(a));
}

static void send_mount_result(SESSION* p, unsigned char result)
{
    sc_packet_mount_result r{};
    r.m_size = sizeof(r);
    r.m_type = PKT_S2C_MOUNT_RESULT;
    r.m_result = result;
    send_packet(p, &r, sizeof(r));
}

static sc_packet_cable make_cable_packet(const CABLE& c, unsigned char add)
{
    sc_packet_cable p{};
    p.m_size = sizeof(p);
    p.m_type = PKT_S2C_CABLE;
    p.m_a = c.a;
    p.m_a_port = c.a_port;
    p.m_b = c.b;
    p.m_b_port = c.b_port;
    p.m_add = add;
    return p;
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

    OBJECT& made = g_objects[new_id];
    const unsigned char tier = OBJECT_SPECS[made.m_type].tier;
    int parent_id;
    unsigned char slot;
    if (tier > 0 && find_free_slot(tier, printer.m_pos, AUTO_ATTACH_RANGE_CM, parent_id, slot))
        mount_to(made, g_objects[parent_id], slot);

    // 재료 차감 (생성이 성공한 뒤에만)
    for (int i = 0; i < rec.num_inputs; ++i)
        change_item(p, rec.inputs[i].item, -static_cast<int>(rec.inputs[i].count));

    // 모두에게 생성 방송 (본인 포함), 요청자에게 결과
    const sc_packet_object_add oa = make_object_add(g_objects[new_id]);
    for (auto& [id, session] : g_players) send_packet(&session, &oa, sizeof(oa));
    send_craft_result(p, r, CRAFT_OK, new_id);
}

// 잡기 요청
// 성공: 모두에게 hold(잡은 사람) / 실패: 요청자에게만 hold(현재 잡은 사람)
// 잠금 순서: 플레이어 -> 시설 (handle_craft와 같음)
void handle_object_grab(SESSION* p, const cs_packet_object_grab* pkt)
{
    std::lock_guard<std::mutex> pl(g_player_lock);
    std::lock_guard<std::mutex> ol(g_object_lock);

    auto it = g_objects.find(pkt->m_id);
    if (it == g_objects.end()) return;                  // 없는 시설: 무시
    OBJECT& o = it->second;

    auto reject = [&]()                                 // 실패 시 요청자에게만 "지금 누가 잡고 있는지"
        {
            const sc_packet_object_hold h = make_hold(o.m_id, o.m_holder);
            send_packet(p, &h, sizeof(h));
        };

    if (OBJECT_SPECS[o.m_type].fixed) { reject(); return; }   // 거주지는 못 잡음
    if (o.m_holder != NO_HOLDER) { reject(); return; }   // 이미 누가 잡음
    if (p->m_held_object != NO_HOLDER) { reject(); return; }   // 나는 이미 다른 걸 잡고 있음

    const V3 d = V3{ p->m_x, p->m_y, p->m_z } - o.m_pos;
    if (dot(d, d) > OBJECT_MOVE_RANGE_CM * OBJECT_MOVE_RANGE_CM) { reject(); return; }   // 15m 밖

    // 플랫폼에 꽂혀 있었으면 뗀다 (3단계에서 장착이 생기면 여기서 떨어짐 알림이 나감)
    if (o.m_parent != NO_PARENT)
    {
        o.m_parent = NO_PARENT;
        o.m_slot = 0;
        broadcast_attach(o);
    }

    o.m_holder = p->m_id;
    p->m_held_object = o.m_id;
    broadcast_hold(o.m_id, p->m_id);

    printf("[object] client %d 시설 %d 잡음\n", p->m_id, o.m_id);
    fflush(stdout);
}

// 끄는 중(m_release = 0) / 놓기(m_release = 1)
void handle_object_drag(SESSION* p, const cs_packet_object_drag* pkt)
{
    std::lock_guard<std::mutex> pl(g_player_lock);
    std::lock_guard<std::mutex> ol(g_object_lock);

    auto it = g_objects.find(pkt->m_id);
    if (it == g_objects.end()) return;
    OBJECT& o = it->second;
    if (o.m_holder != p->m_id) return;                  // 내가 잡은 게 아니면 무시

    // 플레이어에서 15m를 넘으면 15m 지점으로 당긴다
    const V3 me{ p->m_x, p->m_y, p->m_z };
    V3 pos{ pkt->m_x, pkt->m_y, pkt->m_z };
    const V3 d = pos - me;
    const float len2 = dot(d, d);
    if (len2 > OBJECT_MOVE_RANGE_CM * OBJECT_MOVE_RANGE_CM)
        pos = me + d * (OBJECT_MOVE_RANGE_CM / std::sqrt(len2));
    const V3 fwd{ pkt->m_fx, pkt->m_fy, pkt->m_fz };

    if (!pkt->m_release)
    {
        set_pose(o, pos, fwd);
        move_children(o);
        broadcast_move(o, p->m_id);
        return;
    }

    o.m_holder = NO_HOLDER;
    p->m_held_object = NO_HOLDER;

    if (pkt->m_attach_parent != NO_PARENT)
    {
        const unsigned char r = try_mount(o, pkt->m_attach_parent, pkt->m_attach_slot, pos);
        send_mount_result(p, r);
        if (r == MOUNT_OK)
        {
            broadcast_attach(o);
            broadcast_hold(o.m_id, NO_HOLDER);
            printf("[object] client %d 시설 %d -> 시설 %d 슬롯 %d 장착\n",
                p->m_id, o.m_id, o.m_parent, o.m_slot);
            fflush(stdout);
            return;
        }
    }

    // 땅에 놓기 (장착 실패도 여기로)
    if (!snap_to_ground(pos.x, pos.y, pos.z)) pos = o.m_pos;
    set_pose(o, pos, fwd);
    move_children(o);
    broadcast_move(o);
    broadcast_hold(o.m_id, NO_HOLDER);

    printf("[object] client %d 시설 %d 놓음\n", p->m_id, o.m_id);
    fflush(stdout);
}

// 접속이 끊긴 플레이어가 잡고 있던 시설을 그 자리 땅에 내려놓는다
// 반드시 g_player_lock을 잡은 상태에서 부를 것 (disconnect에서 부름)
void release_held_object(SESSION* p)
{
    if (p->m_held_object == NO_HOLDER) return;

    std::lock_guard<std::mutex> ol(g_object_lock);
    auto it = g_objects.find(p->m_held_object);
    p->m_held_object = NO_HOLDER;
    if (it == g_objects.end()) return;
    OBJECT& o = it->second;

    V3 pos = o.m_pos;
    snap_to_ground(pos.x, pos.y, pos.z);
    set_pose(o, pos, o.m_x);
    o.m_holder = NO_HOLDER;

    broadcast_move(o, p->m_id);                         // 끊긴 본인 소켓은 이미 닫혔으니 빼고
    broadcast_hold(o.m_id, NO_HOLDER, p->m_id);
}

// 서버 시작 시 미리 놓는 시설: 거주지 + 소형 프린터 + 둘 사이 케이블 + 모듈 테스트용 플랫폼
void spawn_initial_objects()
{
    const V3 spawn = { PLAYER_SPAWN_X, PLAYER_SPAWN_Y, PLAYER_SPAWN_Z };
    V3 side, t2;
    tangent_basis(normalize(spawn), side, t2);
    const V3 forward = side * -1.f;     // 시작 위치를 바라보게
    const V3 printer_pos = spawn + side * START_PRINTER_DIST_CM;

    std::lock_guard<std::mutex> lk(g_object_lock);
    const int habitat = place_object(OBJ_HABITAT, spawn + side * START_HABITAT_DIST_CM, forward);
    const int printer = place_object(OBJ_SMALL_PRINTER, printer_pos, forward);
    place_object(OBJ_MEDIUM_PLATFORM_A, printer_pos + t2 * 300.f, forward);

    // 첫 제작부터 전력이 들어오게 거주지 0번 포트 - 프린터 0번 포트를 미리 잇는다
    if (habitat >= 0 && printer >= 0)
        g_cables.push_back({ habitat, 0, printer, 0 });
}

// 접속한 클라에게 모든 시설과 케이블을 보낸다
void send_object_list(SESSION* s)
{
    std::lock_guard<std::mutex> lock(g_object_lock);

    // 1회차: 땅에 놓인 시설(부모가 될 수 있는 것), 2회차: 장착된 모듈
    // 장착은 한 단계뿐이라(플랫폼은 다른 곳에 꽂히지 않음) 두 번 돌면 충분하다
    for (int pass = 0; pass < 2; ++pass)
    {
        for (const auto& [id, o] : g_objects)
        {
            if ((o.m_parent == NO_PARENT) != (pass == 0)) continue;
            const sc_packet_object_add oa = make_object_add(o);
            send_packet(s, &oa, sizeof(oa));
        }
    }

    // 케이블은 양 끝 시설이 다 도착한 뒤에
    for (const CABLE& c : g_cables)
    {
        const sc_packet_cable cp = make_cable_packet(c, 1);
        send_packet(s, &cp, sizeof(cp));
    }
}