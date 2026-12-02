#include "Module.h"
#include "Network.h"
#include "Player.h"
#include "Terrain.h"

// 위치와 원하는 앞 방향으로 시설의 자세를 정한다
// 위 = 그 자리에서 행성 바깥 방향, 앞 = forward를 땅과 나란하게 고친 것
// g_object_lock을 잡은 상태에서 부를 것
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
// g_object_lock을 잡은 상태에서 부를 것 (o를 읽으므로)
static obj_transform_net to_transform_net(const OBJECT& o)
{
    obj_transform_net t;
    t.m_x = o.m_pos.x;  t.m_y = o.m_pos.y;  t.m_z = o.m_pos.z;      // 바닥 중앙
    t.m_xx = o.m_x.x;   t.m_xy = o.m_x.y;   t.m_xz = o.m_x.z;       // 앞
    t.m_zx = o.m_z.x;   t.m_zy = o.m_z.y;   t.m_zz = o.m_z.z;       // 위
    return t;
}

// 시설 하나의 생성 패킷을 만든다 (접속 시 목록, 제작 완료 방송에 같이 사용)
// g_object_lock을 잡은 상태에서 부를 것 (o를 읽으므로)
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

// 잠금 필요 없음 (패킷만 만든다)
static sc_packet_object_hold make_hold(int id, int holder)
{
    sc_packet_object_hold h{};
    h.m_size = sizeof(h);
    h.m_type = PKT_S2C_OBJECT_HOLD;
    h.m_id = id;
    h.m_holder = holder;
    return h;
}

// 잡은 사람 변경을 모두에게 (skip_id는 빼고). g_player_lock을 잡은 상태에서 부를 것
static void broadcast_hold(int id, int holder, int skip_id = -1)
{
    const sc_packet_object_hold h = make_hold(id, holder);
    for (auto& [pid, s] : g_players)
        if (pid != skip_id) send_packet(&s, &h, sizeof(h));
}

// 시설 위치를 모두에게 (skip_id는 빼고). holder는 시설의 현재 값. g_player_lock -> g_object_lock을 잡은 상태에서 부를 것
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
// g_object_lock을 잡은 상태에서 부를 것
// tier 모듈이 slot번 칸부터 꽂혔을 때의 월드 위치 (중형 모듈은 두 칸의 가운데)
static V3 slot_world_pos(const OBJECT& parent, int slot, unsigned char tier)
{
    float x, y, z;
    module_slot_local(OBJECT_SPECS[parent.m_type], slot, tier, x, y, z);
    const V3 right = cross(parent.m_z, parent.m_x);     // 언리얼 기준 Z x X = 오른쪽
    return parent.m_pos + parent.m_x * x + right * y + parent.m_z * z;
}

// slot번부터 tier 모듈이 차지할 칸이 전부 비었는지 (중형 모듈은 칸 2개를 차지한다)
// g_object_lock을 잡은 상태에서 부를 것
static bool slots_free(int parent_id, int slot, unsigned char tier, int ignore_id = -1)
{
    const int first = slot, last = slot + module_slot_count(tier) - 1;
    for (const auto& [id, o] : g_objects)
    {
        if (id == ignore_id || o.m_parent != parent_id) continue;
        const int ofirst = o.m_slot, olast = o.m_slot + module_slot_count(OBJECT_SPECS[o.m_type].tier) - 1;
        if (ofirst <= last && first <= olast) return false;
    }
    return true;
}

// 슬롯에 꽂는다 (검사는 부르는 쪽에서). 위치와 방향은 부모를 따른다
// g_object_lock을 잡은 상태에서 부를 것
static void mount_to(OBJECT& o, const OBJECT& parent, unsigned char slot)
{
    o.m_parent = parent.m_id;
    o.m_slot = slot;
    o.m_pos = slot_world_pos(parent, slot, OBJECT_SPECS[o.m_type].tier);
    o.m_x = parent.m_x;
    o.m_z = parent.m_z;
}

// 부모가 움직이면 꽂힌 모듈들의 서버 위치도 따라 옮긴다 (클라에는 따로 안 보냄)
// g_object_lock을 잡은 상태에서 부를 것
static void move_children(const OBJECT& parent)
{
    for (auto& [id, c] : g_objects)
        if (c.m_parent == parent.m_id) mount_to(c, parent, c.m_slot);
}

// 장착 검사 후 통과하면 꽂는다
// g_object_lock을 잡은 상태에서 부를 것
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
    if (!slots_fit(ps, slot, ms.tier))  return MOUNT_WRONG_TIER;      // 칸 크기·개수가 안 맞음
    if (parent.m_holder != NO_HOLDER)   return MOUNT_NOT_ACTIVE;
    if (!slots_free(parent.m_id, slot, ms.tier, o.m_id)) return MOUNT_SLOT_TAKEN;

    const V3 d = slot_world_pos(parent, slot, ms.tier) - drop_pos;
    if (dot(d, d) > ATTACH_RANGE_CM * ATTACH_RANGE_CM) return MOUNT_TOO_FAR;

    mount_to(o, parent, slot);
    return MOUNT_OK;
}

// center에서 range 안, 티어가 맞는 가장 가까운 빈 슬롯
// g_object_lock을 잡은 상태에서 부를 것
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
            if (!slots_fit(ps, s, tier) || !slots_free(id, s, tier)) continue;
            const V3 d = slot_world_pos(parent, s, tier) - center;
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

// g_player_lock -> g_object_lock을 잡은 상태에서 부를 것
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

// 잠금 필요 없음 (요청자 한 명에게만 보낸다)
static void send_mount_result(SESSION* p, unsigned char result)
{
    sc_packet_mount_result r{};
    r.m_size = sizeof(r);
    r.m_type = PKT_S2C_MOUNT_RESULT;
    r.m_result = result;
    send_packet(p, &r, sizeof(r));
}

// 잠금 필요 없음 (패킷만 만든다)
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

// g_object_lock을 잡은 상태에서 부를 것
static V3 port_world_pos(const OBJECT& o, int port)
{
    const PortDef& d = OBJECT_SPECS[o.m_type].ports[port];
    const V3 right = cross(o.m_z, o.m_x);
    return o.m_pos + o.m_x * d.x + right * d.y + o.m_z * d.z;
}

// T1 모듈은 땅에 혼자 있을 때만 포트를 쓸 수 있다
// g_object_lock을 잡은 상태에서 부를 것
static bool port_usable(const OBJECT& o, int port)
{
    const ObjectSpec& s = OBJECT_SPECS[o.m_type];
    if (port >= s.num_ports) return false;
    if (s.ports_ground_only && o.m_parent != NO_PARENT) return false;
    return true;
}

// g_object_lock을 잡은 상태에서 부를 것
static int find_cable_at(int obj, unsigned char port)
{
    for (int i = 0; i < static_cast<int>(g_cables.size()); ++i)
    {
        const CABLE& c = g_cables[i];
        if ((c.a == obj && c.a_port == port) || (c.b == obj && c.b_port == port)) return i;
    }
    return -1;
}

// 누가 이 포트를 원점으로 케이블을 잡고 있는가
// g_player_lock을 잡은 상태에서 부를 것
static bool port_held(int obj, unsigned char port)
{
    for (const auto& [pid, s] : g_players)
        if (s.m_cable_origin == obj && s.m_cable_port == port) return true;
    return false;
}

// g_player_lock -> g_object_lock을 잡은 상태에서 부를 것
static void remove_cable_at(int i)
{
    printf("[cable] 끊김: 시설 %d:%d - 시설 %d:%d\n", g_cables[i].a, g_cables[i].a_port, g_cables[i].b, g_cables[i].b_port);
    fflush(stdout);
    const sc_packet_cable cp = make_cable_packet(g_cables[i], 0);
    for (auto& [pid, s] : g_players) send_packet(&s, &cp, sizeof(cp));
    g_cables.erase(g_cables.begin() + i);
}

// g_player_lock -> g_object_lock을 잡은 상태에서 부를 것
static void cut_cables_of(int obj)
{
    for (int i = static_cast<int>(g_cables.size()) - 1; i >= 0; --i)
        if (g_cables[i].a == obj || g_cables[i].b == obj) remove_cable_at(i);
}

// 시설이 움직인 뒤에 부른다. 길이가 넘친 케이블을 끊는다
// g_player_lock -> g_object_lock을 잡은 상태에서 부를 것
static void check_cable_lengths()
{
    for (int i = static_cast<int>(g_cables.size()) - 1; i >= 0; --i)
    {
        const CABLE& c = g_cables[i];
        auto ia = g_objects.find(c.a);
        auto ib = g_objects.find(c.b);
        if (ia != g_objects.end() && ib != g_objects.end())
        {
            const V3 d = port_world_pos(ia->second, c.a_port) - port_world_pos(ib->second, c.b_port);
            if (dot(d, d) <= CABLE_RANGE_CM * CABLE_RANGE_CM) continue;
        }
        remove_cable_at(i);
    }
}

// g_player_lock -> g_object_lock을 잡은 상태에서 부를 것
static unsigned char try_connect(int a, unsigned char ap, int b, unsigned char bp)
{
    if (a == b) return MOUNT_SAME_OBJECT;
    auto ia = g_objects.find(a);
    auto ib = g_objects.find(b);
    if (ia == g_objects.end() || ib == g_objects.end()) return MOUNT_BAD_OBJECT;
    if (!port_usable(ia->second, ap) || !port_usable(ib->second, bp)) return MOUNT_BAD_PORT;
    if (find_cable_at(b, bp) >= 0 || port_held(b, bp)) return MOUNT_PORT_TAKEN;

    const V3 d = port_world_pos(ia->second, ap) - port_world_pos(ib->second, bp);
    if (dot(d, d) > CABLE_RANGE_CM * CABLE_RANGE_CM) return MOUNT_TOO_FAR;

    const CABLE c{ a, ap, b, bp };
    g_cables.push_back(c);
    const sc_packet_cable cp = make_cable_packet(c, 1);
    for (auto& [pid, s] : g_players) send_packet(&s, &cp, sizeof(cp));
    return MOUNT_OK;
}

// g_player_lock을 잡은 상태에서 부를 것
static void broadcast_cable_hold(int origin, unsigned char port, int holder, int skip_id = -1)
{
    sc_packet_cable_hold h{};
    h.m_size = sizeof(h);
    h.m_type = PKT_S2C_CABLE_HOLD;
    h.m_origin = origin;
    h.m_origin_port = port;
    h.m_holder = holder;
    for (auto& [pid, s] : g_players)
        if (pid != skip_id) send_packet(&s, &h, sizeof(h));
}

// 제작 결과를 요청한 사람에게만 보낸다
// 잠금 필요 없음 (요청자 한 명에게만 보낸다)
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

// 잠금 필요 없음 (패킷만 만든다)
static sc_packet_process_state make_process_state(const OBJECT& o)
{
    sc_packet_process_state ps{};
    ps.m_size = sizeof(ps);
    ps.m_type = PKT_S2C_PROCESS_STATE;
    ps.m_id = o.m_id;
    ps.m_state = o.m_proc_state;
    ps.m_detail = o.m_proc_detail;
    ps.m_done = o.m_proc_done;
    ps.m_total = o.m_proc_total;
    return ps;
}

// g_player_lock -> g_object_lock을 잡은 상태에서 부를 것
static void broadcast_process(const OBJECT& o)
{
    const sc_packet_process_state ps = make_process_state(o);
    for (auto& [pid, s] : g_players) send_packet(&s, &ps, sizeof(ps));

    printf("[process] obj %d state %d recipe %d (%.1f / %.1f U)\n",
        o.m_id, o.m_proc_state, o.m_proc_detail, o.m_proc_done, o.m_proc_total);
    fflush(stdout);
}

// 잠금 필요 없음 (패킷만 만든다)
static sc_packet_slot make_object_slot(const OBJECT& o, unsigned char kind, int i)
{
    sc_packet_slot sp{};
    sp.m_size = sizeof(sp);
    sp.m_type = PKT_S2C_SLOT;
    sp.m_kind = kind;
    sp.m_id = o.m_id;
    sp.m_slot = static_cast<unsigned char>(i);
    sp.m_content = (kind == CONT_OBJECT_IN) ? o.m_in[i] : o.m_out;
    return sp;
}

// g_player_lock -> g_object_lock을 잡은 상태에서 부를 것
static void broadcast_object_slot(const OBJECT& o, unsigned char kind, int i)
{
    const sc_packet_slot sp = make_object_slot(o, kind, i);
    for (auto& [pid, s] : g_players) send_packet(&s, &sp, sizeof(sp));
}

// g_object_lock을 잡은 상태에서 부를 것
static bool within_reach(const SESSION* p, const OBJECT& o)
{
    const V3 d = V3{ p->m_x, p->m_y, p->m_z } - o.m_pos;
    return dot(d, d) <= INTERACT_RANGE_CM * INTERACT_RANGE_CM;
}

// 프린터 넣는 칸의 재료가 레시피와 정확히 같은지 (종류별 개수, 총 개수 모두)
// g_object_lock을 잡은 상태에서 부를 것
static bool inputs_match(const OBJECT& o, const Recipe& rec)
{
    int have[ITEM_COUNT] = {};
    int total = 0;
    for (const item_slot_net& c : o.m_in)
    {
        if (c.m_item == ITEM_NONE) continue;
        ++have[c.m_item];
        ++total;
    }
    if (total != recipe_total_inputs(rec)) return false;
    for (int i = 0; i < rec.num_inputs; ++i)
        if (have[rec.inputs[i].item] != rec.inputs[i].count) return false;
    return true;
}

// 제작 시작: 검사 -> 재료 차감 -> 프린터 진행 시작 -> 모두에게 진행 상황, 요청자에게 결과
// 진행과 완료는 power_tick이 처리한다 (finish_print)
// 잠금 순서: 플레이어 잠금 -> 시설 잠금 (항상 이 순서로. 반대로 잡는 곳이 생기면 데드락)
void handle_craft(SESSION* p, const cs_packet_craft* pkt)
{
    const unsigned char r = pkt->m_recipe;
    if (r >= RECIPE_COUNT) { send_craft_result(p, r, CRAFT_BAD_RECIPE, -1); return; }
    const Recipe& rec = RECIPES[r];

    std::lock_guard<std::mutex> pl(g_player_lock);
    std::lock_guard<std::mutex> ol(g_object_lock);

    // 시설 검사
    auto it = g_objects.find(pkt->m_printer_id);
    if (it == g_objects.end()) { send_craft_result(p, r, CRAFT_BAD_PRINTER, -1); return; }
    OBJECT& printer = it->second;
    if (rec.station != printer.m_type) { send_craft_result(p, r, CRAFT_WRONG_STATION, -1); return; }
    if (printer.m_holder != NO_HOLDER) { send_craft_result(p, r, CRAFT_NOT_ACTIVE, -1);    return; }
    if (printer.m_proc_state != PROC_IDLE) { send_craft_result(p, r, CRAFT_BUSY, -1);          return; }

    // 거리 검사 (플레이어 <-> 시설)
    if (!within_reach(p, printer)) { send_craft_result(p, r, CRAFT_TOO_FAR, -1); return; }

    // 재료 검사: 넣는 칸의 내용이 레시피와 정확히 같아야 한다. 시작하면 넣는 칸이 잠긴다 (m_proc_state != IDLE)
    if (!inputs_match(printer, rec)) { send_craft_result(p, r, CRAFT_NO_MATERIAL, -1); return; }

    // 진행 시작. 전력이 없으면 멈춘 상태로 시작해서, 전력이 들어오면 power_tick이 RUNNING으로 바꾼다
    printer.m_proc_owner = p->m_id;
    printer.m_proc_state = (printer.m_power_ratio > 0.f) ? PROC_RUNNING : PROC_PAUSED;
    printer.m_proc_detail = r;
    printer.m_proc_done = 0.f;
    printer.m_proc_total = recipe_total_inputs(rec) * OBJECT_SPECS[printer.m_type].unit_energy;

    broadcast_process(printer);
    send_craft_result(p, r, CRAFT_OK, printer.m_id);
}

// 프린터 제작 완료: 결과를 만들고 프린터를 비운다
//   시설: 프린터 왼쪽에 놓고, 근처에 맞는 빈 슬롯이 있으면 자동 장착
//   아이템: 시작한 사람 가방으로 (꽉 차면 그 사람 발밑, 접속을 끊었으면 프린터 옆 땅)
// g_player_lock -> g_object_lock을 잡은 상태에서 부를 것
static void finish_print(int printer_id)
{
    const OBJECT printer = g_objects[printer_id];       // 복사해 둠 (place_object가 g_objects에 추가하면 참조가 무효가 될 수 있음)
    const Recipe& rec = RECIPES[printer.m_proc_detail];
    const V3 left = cross(printer.m_x, printer.m_z);    // 언리얼 기준 Z x X = 오른쪽 -> 순서를 바꾸면 왼쪽

    if (rec.output_kind == OUT_ITEM)
    {
        auto owner = g_players.find(printer.m_proc_owner);
        if (owner != g_players.end()) add_item(&owner->second, rec.output);
        else drop_at(printer.m_pos + left * CRAFT_SPAWN_DIST_CM, { rec.output, 0 }, -1);
    }
    else
    {
        int new_id = place_object(rec.output, printer.m_pos + left * CRAFT_SPAWN_DIST_CM, printer.m_x);
        if (new_id < 0) new_id = place_object(rec.output, printer.m_pos, printer.m_x);    // 옆에 땅이 없으면 프린터 자리에
        if (new_id < 0) return;                         // 그래도 실패하면 다음 틱에 다시 시도

        OBJECT& made = g_objects[new_id];
        const unsigned char tier = OBJECT_SPECS[made.m_type].tier;
        int parent_id;
        unsigned char slot;
        if (tier > 0 && find_free_slot(tier, printer.m_pos, AUTO_ATTACH_RANGE_CM, parent_id, slot))
            mount_to(made, g_objects[parent_id], slot);

        const sc_packet_object_add oa = make_object_add(made);
        for (auto& [pid, s] : g_players) send_packet(&s, &oa, sizeof(oa));
    }

    OBJECT& pr = g_objects[printer_id];
    for (int i = 0; i < PRINTER_INPUT_SLOTS; ++i)
    {
        if (pr.m_in[i].m_item == ITEM_NONE) continue;
        pr.m_in[i] = { ITEM_NONE, 0 };
        broadcast_object_slot(pr, CONT_OBJECT_IN, i);
    }
    pr.m_proc_state = PROC_IDLE;
    pr.m_proc_done = pr.m_proc_total;                   // 완료 = done이 total과 같은 IDLE
    broadcast_process(pr);
}

// 잠금 필요 없음 (표만 읽는다)
static const FuelDef* find_fuel(unsigned char item)
{
    for (const FuelDef& f : FUELS)
        if (f.item == item) return &f;
    return nullptr;
}

// 잠금 필요 없음 (표만 읽는다)
static const SmeltRecipe* find_smelt(unsigned char item)
{
    for (const SmeltRecipe& r : SMELT_RECIPES)
        if (r.input == item) return &r;
    return nullptr;
}

// 이 시설 넣는 칸에 item을 넣을 수 있는지. 프린터는 아무거나 (레시피는 [제작] 때 검사)
// 잠금 필요 없음 (표만 읽는다)
static bool in_slot_accepts(unsigned char obj_type, unsigned char item)
{
    if (obj_type == OBJ_SMALL_GENERATOR)  return find_fuel(item) != nullptr;
    if (obj_type == OBJ_SMELTING_FURNACE) return find_smelt(item) != nullptr;
    return true;
}

// 발전기·용광로는 넣자마자 시작한다 (넣은 건 뺄 수 없다). 프린터는 [제작] 버튼으로 시작하므로 아무것도 안 함
// g_player_lock -> g_object_lock을 잡은 상태에서 부를 것
static void start_on_insert(OBJECT& o)
{
    const unsigned char item = o.m_in[0].m_item;
    if (o.m_type == OBJ_SMALL_GENERATOR)
    {
        o.m_proc_state = PROC_RUNNING;                  // 전력과 무관하게 탄다
        o.m_proc_total = find_fuel(item)->energy;
    }
    else if (o.m_type == OBJ_SMELTING_FURNACE)
    {
        if (o.m_out.m_item != ITEM_NONE)  o.m_proc_state = PROC_BLOCKED;
        else                              o.m_proc_state = (o.m_power_ratio > 0.f) ? PROC_RUNNING : PROC_PAUSED;
        o.m_proc_total = find_smelt(item)->energy;
    }
    else return;

    o.m_proc_detail = item;
    o.m_proc_done = 0.f;
    broadcast_process(o);
}

// 발전기 연료가 다 탐: 넣는 칸을 비운다
// g_player_lock -> g_object_lock을 잡은 상태에서 부를 것
static void finish_burn(OBJECT& o)
{
    o.m_in[0] = { ITEM_NONE, 0 };
    broadcast_object_slot(o, CONT_OBJECT_IN, 0);
    o.m_proc_state = PROC_IDLE;
    o.m_proc_done = o.m_proc_total;
    broadcast_process(o);
}

// 용광로 제련 완료: 넣는 칸 -> 완성 칸 (완성 칸이 빈 것은 power_tick이 확인한 뒤에만 부른다)
// g_player_lock -> g_object_lock을 잡은 상태에서 부를 것
static void finish_smelt(OBJECT& o)
{
    o.m_out = { find_smelt(o.m_proc_detail)->output, 0 };
    o.m_in[0] = { ITEM_NONE, 0 };
    broadcast_object_slot(o, CONT_OBJECT_IN, 0);
    broadcast_object_slot(o, CONT_OBJECT_OUT, 0);
    o.m_proc_state = PROC_IDLE;
    o.m_proc_done = o.m_proc_total;
    broadcast_process(o);
}

// 시설 종류에 맞는 완료 처리
// g_player_lock -> g_object_lock을 잡은 상태에서 부를 것
static void finish_process(int id)
{
    OBJECT& o = g_objects[id];
    if (o.m_type == OBJ_SMALL_GENERATOR)       finish_burn(o);
    else if (o.m_type == OBJ_SMELTING_FURNACE) finish_smelt(o);
    else                                       finish_print(id);
}

// 제작 취소 (프린터만. 용광로는 취소 없음): 재료는 넣는 칸에 그대로 남고 잠금만 풀린다
// 잠금 순서: 플레이어 -> 시설 (handle_craft와 같음)
void handle_craft_cancel(SESSION* p, const cs_packet_craft_cancel* pkt)
{
    std::lock_guard<std::mutex> pl(g_player_lock);
    std::lock_guard<std::mutex> ol(g_object_lock);

    auto it = g_objects.find(pkt->m_printer_id);
    if (it == g_objects.end()) { send_craft_result(p, 0, CRAFT_BAD_PRINTER, -1); return; }
    OBJECT& printer = it->second;
    const unsigned char r = printer.m_proc_detail;

    if (OBJECT_SPECS[printer.m_type].unit_energy <= 0.f) { send_craft_result(p, r, CRAFT_WRONG_STATION, -1); return; }   // 프린터가 아님
    if (printer.m_proc_state == PROC_IDLE) { send_craft_result(p, r, CRAFT_NOT_RUNNING, -1);   return; }

    const V3 d = V3{ p->m_x, p->m_y, p->m_z } - printer.m_pos;
    if (dot(d, d) > INTERACT_RANGE_CM * INTERACT_RANGE_CM) { send_craft_result(p, r, CRAFT_TOO_FAR, -1); return; }

    printer.m_proc_state = PROC_IDLE;
    printer.m_proc_done = 0.f;                          // 취소 = done이 0인 IDLE
    broadcast_process(printer);
    send_craft_result(p, r, CRAFT_OK, printer.m_id);
}

// 실제 옮기기. 결과 코드를 돌려준다
// g_player_lock -> g_object_lock을 잡은 상태에서 부를 것
static unsigned char do_item_move(SESSION* p, const cs_packet_item_move* m)
{
    // 출발지가 가방
    if (m->m_src_kind == CONT_INVENTORY)
    {
        if (m->m_src_slot >= INVENTORY_SLOTS) return MOVE_BAD_SOURCE;
        item_slot_net& src = p->m_slots[m->m_src_slot];
        if (src.m_item == ITEM_NONE) return MOVE_EMPTY_SOURCE;

        if (m->m_dst_kind == CONT_INVENTORY)                // 가방끼리 자리 바꾸기
        {
            if (m->m_dst_slot >= INVENTORY_SLOTS) return MOVE_BAD_TARGET;
            std::swap(src, p->m_slots[m->m_dst_slot]);
            send_inventory_slot(p, m->m_src_slot);
            send_inventory_slot(p, m->m_dst_slot);
            return MOVE_OK;
        }
        if (m->m_dst_kind == CONT_GROUND)                   // 버리기
        {
            drop_to_ground(p, src, true);
            src = { ITEM_NONE, 0 };
            send_inventory_slot(p, m->m_src_slot);
            return MOVE_OK;
        }
        if (m->m_dst_kind == CONT_OBJECT_IN)                // 시설에 넣기
        {
            auto it = g_objects.find(m->m_dst_id);
            if (it == g_objects.end()) return MOVE_BAD_TARGET;
            OBJECT& o = it->second;
            if (m->m_dst_slot >= OBJECT_SPECS[o.m_type].in_slots) return MOVE_BAD_TARGET;
            if (!within_reach(p, o)) return MOVE_TOO_FAR;
            if (o.m_proc_state != PROC_IDLE) return MOVE_LOCKED;
            if (o.m_in[m->m_dst_slot].m_item != ITEM_NONE) return MOVE_TARGET_TAKEN;
            if (!in_slot_accepts(o.m_type, src.m_item)) return MOVE_NOT_ALLOWED;

            o.m_in[m->m_dst_slot] = src;
            src = { ITEM_NONE, 0 };
            send_inventory_slot(p, m->m_src_slot);
            broadcast_object_slot(o, CONT_OBJECT_IN, m->m_dst_slot);
            start_on_insert(o);
            return MOVE_OK;
        }
        return MOVE_BAD_TARGET;
    }

    // 출발지가 시설 칸 -> 가방으로만
    if (m->m_src_kind != CONT_OBJECT_IN && m->m_src_kind != CONT_OBJECT_OUT) return MOVE_BAD_SOURCE;
    if (m->m_dst_kind != CONT_INVENTORY) return MOVE_BAD_TARGET;

    auto it = g_objects.find(m->m_src_id);
    if (it == g_objects.end()) return MOVE_BAD_SOURCE;
    OBJECT& o = it->second;
    const bool from_in = (m->m_src_kind == CONT_OBJECT_IN);
    const ObjectSpec& spec = OBJECT_SPECS[o.m_type];
    if (m->m_src_slot >= (from_in ? spec.in_slots : spec.out_slots)) return MOVE_BAD_SOURCE;
    if (!within_reach(p, o)) return MOVE_TOO_FAR;
    if (from_in && o.m_proc_state != PROC_IDLE) return MOVE_LOCKED;

    item_slot_net& src = from_in ? o.m_in[m->m_src_slot] : o.m_out;
    if (src.m_item == ITEM_NONE) return MOVE_EMPTY_SOURCE;

    // 고른 가방 칸이 비었으면 거기, 아니면 앞 칸부터 빈 곳
    int dst = (m->m_dst_slot < INVENTORY_SLOTS && p->m_slots[m->m_dst_slot].m_item == ITEM_NONE) ? m->m_dst_slot : -1;
    for (int i = 0; dst < 0 && i < INVENTORY_SLOTS; ++i)
        if (p->m_slots[i].m_item == ITEM_NONE) dst = i;
    if (dst < 0) return MOVE_NO_SPACE;

    p->m_slots[dst] = src;
    src = { ITEM_NONE, 0 };
    send_inventory_slot(p, dst);
    broadcast_object_slot(o, m->m_src_kind, m->m_src_slot);
    return MOVE_OK;
}

// 아이템 하나 옮기기. 바뀐 칸은 slot 패킷, 요청자에게 move_result
// 잠금 순서: 플레이어 -> 시설
void handle_item_move(SESSION* p, const cs_packet_item_move* pkt)
{
    std::lock_guard<std::mutex> pl(g_player_lock);
    std::lock_guard<std::mutex> ol(g_object_lock);

    sc_packet_move_result mr{};
    mr.m_size = sizeof(mr);
    mr.m_type = PKT_S2C_MOVE_RESULT;
    mr.m_result = do_item_move(p, pkt);
    send_packet(p, &mr, sizeof(mr));

    printf("[move] client %d (%d,%d,%d) -> (%d,%d,%d) 결과=%d\n", p->m_id,
        pkt->m_src_kind, pkt->m_src_id, pkt->m_src_slot, pkt->m_dst_kind, pkt->m_dst_id, pkt->m_dst_slot, mr.m_result);
    fflush(stdout);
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
    if (p->m_held_object != NO_HOLDER || p->m_cable_origin != NO_HOLDER) { reject(); return; }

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
    if (o.m_holder != p->m_id) return;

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
        check_cable_lengths();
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
            if (OBJECT_SPECS[o.m_type].ports_ground_only) cut_cables_of(o.m_id);
            check_cable_lengths();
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
    check_cable_lengths();
    broadcast_move(o);
    broadcast_hold(o.m_id, NO_HOLDER);

    printf("[object] client %d 시설 %d 놓음\n", p->m_id, o.m_id);
    fflush(stdout);
}

// 접속이 끊긴 플레이어가 잡고 있던 시설·케이블을 놓는다
// 반드시 g_player_lock을 잡은 상태에서 부를 것 (disconnect에서 부름)
void release_held_object(SESSION* p)
{
    std::lock_guard<std::mutex> ol(g_object_lock);

    if (p->m_cable_origin != NO_HOLDER)
    {
        broadcast_cable_hold(p->m_cable_origin, p->m_cable_port, NO_HOLDER, p->m_id);
        p->m_cable_origin = NO_HOLDER;
    }

    if (p->m_held_object == NO_HOLDER) return;
    auto it = g_objects.find(p->m_held_object);
    p->m_held_object = NO_HOLDER;
    if (it == g_objects.end()) return;
    OBJECT& o = it->second;

    V3 pos = o.m_pos;
    snap_to_ground(pos.x, pos.y, pos.z);
    set_pose(o, pos, o.m_x);
    o.m_holder = NO_HOLDER;
    move_children(o);
    check_cable_lengths();

    broadcast_move(o, p->m_id);
    broadcast_hold(o.m_id, NO_HOLDER, p->m_id);
}

// 빈 포트: 새 케이블 (원점 = 이 포트) / 꽂힌 포트: 뽑아서 잡기 (원점 = 반대쪽)
// 실패하면 요청자에게만 mount_result
void handle_cable_grab(SESSION* p, const cs_packet_cable_grab* pkt)
{
    std::lock_guard<std::mutex> pl(g_player_lock);
    std::lock_guard<std::mutex> ol(g_object_lock);

    if (p->m_held_object != NO_HOLDER || p->m_cable_origin != NO_HOLDER)
    {
        send_mount_result(p, MOUNT_ALREADY_HOLDING);
        return;
    }

    auto it = g_objects.find(pkt->m_obj);
    if (it == g_objects.end()) { send_mount_result(p, MOUNT_BAD_OBJECT); return; }
    const OBJECT& o = it->second;
    if (!port_usable(o, pkt->m_port)) { send_mount_result(p, MOUNT_BAD_PORT);   return; }
    if (port_held(o.m_id, pkt->m_port)) { send_mount_result(p, MOUNT_NOT_ACTIVE); return; }

    const V3 d = V3{ p->m_x, p->m_y, p->m_z } - o.m_pos;
    if (dot(d, d) > OBJECT_MOVE_RANGE_CM * OBJECT_MOVE_RANGE_CM) { send_mount_result(p, MOUNT_TOO_FAR); return; }

    int origin = o.m_id;
    unsigned char origin_port = pkt->m_port;
    const int ci = find_cable_at(o.m_id, pkt->m_port);
    if (ci >= 0)
    {
        const CABLE c = g_cables[ci];
        const bool grabbed_a = (c.a == o.m_id && c.a_port == pkt->m_port);
        origin = grabbed_a ? c.b : c.a;
        origin_port = grabbed_a ? c.b_port : c.a_port;
        remove_cable_at(ci);
    }

    p->m_cable_origin = origin;
    p->m_cable_port = origin_port;
    broadcast_cable_hold(origin, origin_port, p->m_id);
}

void handle_cable_drag(SESSION* p, const cs_packet_cable_drag* pkt)
{
    std::lock_guard<std::mutex> pl(g_player_lock);
    if (p->m_cable_origin == NO_HOLDER) return;

    sc_packet_cable_drag d{};
    d.m_size = sizeof(d);
    d.m_type = PKT_S2C_CABLE_DRAG;
    d.m_origin = p->m_cable_origin;
    d.m_origin_port = p->m_cable_port;
    d.m_x = pkt->m_x;
    d.m_y = pkt->m_y;
    d.m_z = pkt->m_z;
    for (auto& [pid, s] : g_players)
        if (pid != p->m_id) send_packet(&s, &d, sizeof(d));
}

// m_target = NO_PARENT면 취소 (케이블이 없어짐). 꽂기는 성공·실패를 mount_result로 알린다
void handle_cable_release(SESSION* p, const cs_packet_cable_release* pkt)
{
    std::lock_guard<std::mutex> pl(g_player_lock);
    std::lock_guard<std::mutex> ol(g_object_lock);

    if (p->m_cable_origin == NO_HOLDER) return;
    const int origin = p->m_cable_origin;
    const unsigned char origin_port = p->m_cable_port;
    p->m_cable_origin = NO_HOLDER;
    broadcast_cable_hold(origin, origin_port, NO_HOLDER);

    if (pkt->m_target == NO_PARENT) return;

    const unsigned char r = try_connect(origin, origin_port, pkt->m_target, pkt->m_port);
    send_mount_result(p, r);
    printf("[cable] client %d 시설 %d:%d -> 시설 %d:%d 결과=%d\n",
        p->m_id, origin, origin_port, pkt->m_target, pkt->m_port, r);
    fflush(stdout);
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
    const int platform = place_object(OBJ_SMALL_PLATFORM, printer_pos + t2 * 300.f, forward);   // 시작 소형 플랫폼 (T1 1칸)

    // 첫 제작부터 전력이 들어오게 거주지 0번 포트 - 프린터 0번 포트를 미리 잇는다
    if (habitat >= 0 && printer >= 0)
        g_cables.push_back({ habitat, 0, printer, 0 });

    // 프린터를 플랫폼에 꽂으면 위 케이블은 끊긴다(T1 모듈 규칙) -> 거주지 1번 포트 - 플랫폼 0번 포트도 미리 잇는다 [12/02]
    // 플랫폼에 꽂힌 모듈은 플랫폼과 같은 전력망이라 꽂자마자 전기가 들어온다 (거주지와 약 4.2m)
    if (habitat >= 0 && platform >= 0)
        g_cables.push_back({ habitat, 1, platform, 0 });

    printf("[object] 시작 배치: 거주지 %d, 프린터 %d, 플랫폼 %d, 케이블 %d개\n", habitat, printer, platform, (int)g_cables.size());
    for (const CABLE& c : g_cables)
    {
        const V3 d = port_world_pos(g_objects[c.a], c.a_port) - port_world_pos(g_objects[c.b], c.b_port);
        printf("[cable] 시작: 시설 %d:%d - 시설 %d:%d (%.0fcm)\n", c.a, c.a_port, c.b, c.b_port, std::sqrt(dot(d, d)));
    }
    fflush(stdout);
}

// 유니온-파인드: x가 속한 전력망의 대표 id
// 잠금 필요 없음 (지역 변수만 다룬다)
static int find_root(std::unordered_map<int, int>& up, int x)
{
    while (up[x] != x)
    {
        up[x] = up[up[x]];      // 경로를 반씩 줄여 다음 찾기를 빠르게
        x = up[x];
    }
    return x;
}

// 잠금 필요 없음 (지역 변수만 다룬다)
static void unite(std::unordered_map<int, int>& up, int a, int b)
{
    up[find_root(up, a)] = find_root(up, b);
}

// 지금 이 시설이 전력망에 내보내는 양 (U/s). 발전기는 연료가 탈 때만
// g_object_lock을 잡은 상태에서 부를 것
static float supply_of(const OBJECT& o)
{
    if (o.m_type == OBJ_SMALL_GENERATOR && o.m_proc_state != PROC_RUNNING) return 0.f;
    return OBJECT_SPECS[o.m_type].produce;
}

// 지금 이 시설이 전력망에서 쓰는 양 (U/s). 일이 걸려 있으면 멈춰 있어도 요구한다
// g_object_lock을 잡은 상태에서 부를 것
static float demand_of(const OBJECT& o)
{
    if (o.m_proc_state == PROC_RUNNING || o.m_proc_state == PROC_PAUSED)
        return OBJECT_SPECS[o.m_type].consume;
    return 0.f;
}

// 잠금 필요 없음 (패킷만 만든다)
static sc_packet_power_state make_power_state(const OBJECT& o)
{
    sc_packet_power_state ps{};
    ps.m_size = sizeof(ps);
    ps.m_type = PKT_S2C_POWER_STATE;
    ps.m_id = o.m_id;
    ps.m_state = o.m_power_state;
    ps.m_ratio = o.m_power_ratio;
    return ps;
}

// 전력망을 다시 계산하고, 상태가 바뀐 시설만 모두에게 보낸다
static void power_tick()
{
    std::lock_guard<std::mutex> pl(g_player_lock);
    std::lock_guard<std::mutex> ol(g_object_lock);

    // 1. 묶기: 케이블 양 끝, 플랫폼(거주지)과 거기 꽂힌 모듈
    std::unordered_map<int, int> up;
    for (const auto& [id, o] : g_objects) up[id] = id;
    for (const CABLE& c : g_cables) unite(up, c.a, c.b);
    for (const auto& [id, o] : g_objects)
        if (o.m_parent != NO_PARENT) unite(up, id, o.m_parent);

    // 2. 전력망마다 합계
    struct Sum { float supply = 0.f, demand = 0.f; };
    std::unordered_map<int, Sum> sums;
    for (const auto& [id, o] : g_objects)
    {
        Sum& s = sums[find_root(up, id)];
        s.supply += supply_of(o);
        s.demand += demand_of(o);
    }

    // 3. 시설마다 상태 정하고, 바뀐 것만 전송
    for (auto& [id, o] : g_objects)
    {
        const ObjectSpec& spec = OBJECT_SPECS[o.m_type];
        const Sum& s = sums[find_root(up, id)];

        unsigned char state;
        float ratio;
        if (spec.produce == 0.f && spec.consume == 0.f) { state = PWR_NONE; ratio = 0.f; }    // 플랫폼
        else if (s.supply <= 0.f) { state = PWR_OFF;  ratio = 0.f; }
        else if (s.demand <= s.supply) { state = PWR_ON;   ratio = 1.f; }
        else { state = PWR_LOW;  ratio = s.supply / s.demand; }

        if (state == o.m_power_state && std::fabs(ratio - o.m_power_ratio) < POWER_RATIO_SEND_STEP)
            continue;

        o.m_power_state = state;
        o.m_power_ratio = ratio;
        const sc_packet_power_state ps = make_power_state(o);
        for (auto& [pid, sess] : g_players) send_packet(&sess, &ps, sizeof(ps));

        printf("[power] obj %d state %d ratio %.2f (supply %.1f / demand %.1f)\n",
            id, state, ratio, s.supply, s.demand);
        fflush(stdout);
    }

    // 4. 걸려 있는 일을 진행
    //    발전기: 전력과 무관하게 produce로 탄다
    //    용광로: 완성 칸이 차 있으면 BLOCKED (진행도 요구도 없음)
    //    그 외: 전력 비율만큼 (0이면 PAUSED)
    std::vector<int> finished;
    for (auto& [id, o] : g_objects)
    {
        if (o.m_proc_state == PROC_IDLE) continue;
        const ObjectSpec& spec = OBJECT_SPECS[o.m_type];

        unsigned char next;
        float rate;
        if (o.m_type == OBJ_SMALL_GENERATOR) { next = PROC_RUNNING; rate = spec.produce; }
        else if (o.m_out.m_item != ITEM_NONE) { next = PROC_BLOCKED; rate = 0.f; }
        else
        {
            next = (o.m_power_ratio > 0.f) ? PROC_RUNNING : PROC_PAUSED;
            rate = spec.consume * o.m_power_ratio;
        }

        if (next != o.m_proc_state)
        {
            o.m_proc_state = next;
            broadcast_process(o);
        }
        if (next != PROC_RUNNING) continue;

        o.m_proc_done += rate * POWER_TICK;
        if (o.m_proc_done >= o.m_proc_total) finished.push_back(id);
    }

    // 완료 처리는 반복이 끝난 뒤에 (place_object가 g_objects에 추가하면 반복 중인 목록이 깨진다)
    for (int id : finished) finish_process(id);
}

// 별도 쓰레드가 실행 (main에서 시작)
void power_loop()
{
    while (true)
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(static_cast<int>(POWER_TICK * 1000)));
        power_tick();
    }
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

    // 전력 상태는 시설이 다 도착한 뒤에
    for (const auto& [id, o] : g_objects)
    {
        if (o.m_power_state == PWR_NONE) continue;
        const sc_packet_power_state ps = make_power_state(o);
        send_packet(s, &ps, sizeof(ps));
    }

    // 진행 중인 일 (중간에 들어온 사람도 진행 막대를 보게)
    for (const auto& [id, o] : g_objects)
    {
        if (o.m_proc_state == PROC_IDLE) continue;
        const sc_packet_process_state ps = make_process_state(o);
        send_packet(s, &ps, sizeof(ps));
    }

    // 시설 칸 (넣는 칸, 완성 칸)
    for (const auto& [id, o] : g_objects)
    {
        const ObjectSpec& spec = OBJECT_SPECS[o.m_type];
        for (int i = 0; i < spec.in_slots; ++i)
        {
            const sc_packet_slot sp = make_object_slot(o, CONT_OBJECT_IN, i);
            send_packet(s, &sp, sizeof(sp));
        }
        if (spec.out_slots > 0)
        {
            const sc_packet_slot sp = make_object_slot(o, CONT_OBJECT_OUT, 0);
            send_packet(s, &sp, sizeof(sp));
        }
    }
}