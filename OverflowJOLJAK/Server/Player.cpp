#include "Player.h"
#include "Network.h"
#include "Terrain.h"

// 총알 발사할 때 호출되는 함수로, 다른 클라이언트에서 발사하는 총알 보려고 만듦
void broadcast_fire_event(SESSION* shooter, const cs_packet_player_fire* pkt)
{
    sc_packet_player_fire fp;
    fp.m_size = sizeof(fp);
    fp.m_type = PKT_S2C_PLAYER_FIRE;
    fp.m_shooter_id = shooter->m_id;
    fp.m_muzzle_x = pkt->m_muzzle_x;
    fp.m_muzzle_y = pkt->m_muzzle_y;
    fp.m_muzzle_z = pkt->m_muzzle_z;
    fp.m_dir_x = pkt->m_dir_x;
    fp.m_dir_y = pkt->m_dir_y;
    fp.m_dir_z = pkt->m_dir_z;

    std::lock_guard<std::mutex> lock(g_player_lock);
    for (auto& [id, session] : g_players)
    {
        if (id == shooter->m_id) continue;   // 쏜 사람 본인은 제외
        send_packet(&session, &fp, sizeof(fp));
    }
}

// 가방 i번 칸을 본인에게 알린다
// g_player_lock을 잡은 상태에서 부를 것
void send_inventory_slot(SESSION* s, int i)
{
    sc_packet_slot sp{};
    sp.m_size = sizeof(sp);
    sp.m_type = PKT_S2C_SLOT;
    sp.m_kind = CONT_INVENTORY;
    sp.m_id = s->m_id;
    sp.m_slot = static_cast<unsigned char>(i);
    sp.m_content = s->m_slots[i];
    send_packet(s, &sp, sizeof(sp));
}

// 접속 시 가방 24칸 전부
// 잠금 필요 없음 (접속 직후라 아직 아무도 이 가방을 건드리지 않는다)
void send_inventory(SESSION* s)
{
    for (int i = 0; i < INVENTORY_SLOTS; ++i) send_inventory_slot(s, i);
}

// g_player_lock을 잡은 상태에서 부를 것
int count_item(const SESSION* s, unsigned char item)
{
    int n = 0;
    for (const item_slot_net& c : s->m_slots)
        if (c.m_item == item) ++n;
    return n;
}

// 앞 칸부터 빈 곳에 1개. 빈 칸이 없으면 false (9-2에서 발밑에 떨어뜨리게 바꾼다)
// g_player_lock을 잡은 상태에서 부를 것
bool add_item(SESSION* s, unsigned char item, unsigned short value)
{
    for (int i = 0; i < INVENTORY_SLOTS; ++i)
    {
        if (s->m_slots[i].m_item != ITEM_NONE) continue;
        s->m_slots[i] = { item, value };
        send_inventory_slot(s, i);
        printf("[item] client %d 칸 %d <- item %d\n", s->m_id, i, item);
        fflush(stdout);
        return true;
    }
    printf("[item] client %d 가방 꽉 참, item %d 버려짐\n", s->m_id, item);
    fflush(stdout);
    drop_to_ground(s, { item, value }, false);
    return false;
}

// 앞 칸부터 count개. 모자라면 아무것도 안 빼고 false
// g_player_lock을 잡은 상태에서 부를 것
bool remove_items(SESSION* s, unsigned char item, int count)
{
    if (count_item(s, item) < count) return false;
    for (int i = 0; i < INVENTORY_SLOTS && count > 0; ++i)
    {
        if (s->m_slots[i].m_item != item) continue;
        s->m_slots[i] = { ITEM_NONE, 0 };
        send_inventory_slot(s, i);
        --count;
    }
    return true;
}

// 가방에 있는 모든 용기의 흙 합
// g_player_lock을 잡은 상태에서 부를 것
int soil_total(const SESSION* s)
{
    int n = 0;
    for (const item_slot_net& c : s->m_slots)
        if (c.m_item == ITEM_SMALL_CANISTER) n += c.m_value;
    return n;
}

// 앞 칸 용기부터 채운다. 다 차면 나머지는 버려짐
// g_player_lock을 잡은 상태에서 부를 것
int add_soil(SESSION* s, int amount)
{
    int added = 0;
    for (int i = 0; i < INVENTORY_SLOTS && amount > 0; ++i)
    {
        item_slot_net& c = s->m_slots[i];
        if (c.m_item != ITEM_SMALL_CANISTER || c.m_value >= SOIL_CAPACITY) continue;
        const int put = (std::min)(amount, SOIL_CAPACITY - static_cast<int>(c.m_value));
        c.m_value = static_cast<unsigned short>(c.m_value + put);
        amount -= put;
        added += put;
        send_inventory_slot(s, i);
    }
    return added;
}

// 앞 칸 용기부터 쓴다
// g_player_lock을 잡은 상태에서 부를 것
int take_soil(SESSION* s, int amount)
{
    int taken = 0;
    for (int i = 0; i < INVENTORY_SLOTS && amount > 0; ++i)
    {
        item_slot_net& c = s->m_slots[i];
        if (c.m_item != ITEM_SMALL_CANISTER || c.m_value == 0) continue;
        const int use = (std::min)(amount, static_cast<int>(c.m_value));
        c.m_value = static_cast<unsigned short>(c.m_value - use);
        amount -= use;
        taken += use;
        send_inventory_slot(s, i);
    }
    return taken;
}

// 잠금 필요 없음 (패킷만 만든다)
static sc_packet_ground_item_add make_ground_add(const GROUND_ITEM& g)
{
    sc_packet_ground_item_add ga{};
    ga.m_size = sizeof(ga);
    ga.m_type = PKT_S2C_GROUND_ITEM_ADD;
    ga.m_id = g.m_id;
    ga.m_content = g.m_content;
    ga.m_x = g.m_pos.x;
    ga.m_y = g.m_pos.y;
    ga.m_z = g.m_pos.z;
    return ga;
}

// pos 아래 바닥에 떨어뜨리고 모두에게 알린다. dropper는 GROUND_PICKUP_DELAY초 동안 못 줍는다 (-1이면 누구나 바로)
// g_player_lock을 잡은 상태에서 부를 것
void drop_at(V3 pos, item_slot_net content, int dropper)
{
    GROUND_ITEM g;
    g.m_id = g_next_ground_id++;
    g.m_content = content;
    g.m_pos = pos;
    snap_to_ground(g.m_pos.x, g.m_pos.y, g.m_pos.z);               // 못 찾으면 pos 그대로
    if (dropper >= 0)
    {
        g.m_dropper = dropper;
        g.m_pickup_after = std::chrono::steady_clock::now()
            + std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::duration<float>(GROUND_PICKUP_DELAY));
    }
    g_ground_items[g.m_id] = g;

    const sc_packet_ground_item_add ga = make_ground_add(g);
    for (auto& [pid, sess] : g_players) send_packet(&sess, &ga, sizeof(ga));

    printf("[ground] 자원 %d 생성 (item %d)\n", g.m_id, content.m_item);
    fflush(stdout);
}

// s의 발밑에 떨어뜨린다
// g_player_lock을 잡은 상태에서 부를 것
void drop_to_ground(SESSION* s, item_slot_net content, bool by_hand)
{
    drop_at({ s->m_x, s->m_y, s->m_z }, content, by_hand ? s->m_id : -1);
}

// s 주변 GROUND_PICKUP_RANGE_CM 안의 자원을 빈 칸이 있는 만큼 줍는다
// g_player_lock을 잡은 상태에서 부를 것
void pickup_ground_items(SESSION* s)
{
    if (g_ground_items.empty()) return;

    const V3 me{ s->m_x, s->m_y, s->m_z };
    const auto now = std::chrono::steady_clock::now();
    for (auto it = g_ground_items.begin(); it != g_ground_items.end(); )
    {
        const GROUND_ITEM& g = it->second;
        const V3 d = g.m_pos - me;
        const bool close = dot(d, d) <= GROUND_PICKUP_RANGE_CM * GROUND_PICKUP_RANGE_CM;
        const bool blocked = (g.m_dropper == s->m_id && now < g.m_pickup_after);
        if (!close || blocked || count_item(s, ITEM_NONE) == 0) { ++it; continue; }

        sc_packet_ground_item_remove gr{};
        gr.m_size = sizeof(gr);
        gr.m_type = PKT_S2C_GROUND_ITEM_REMOVE;
        gr.m_id = g.m_id;
        gr.m_picker = s->m_id;
        for (auto& [pid, sess] : g_players) send_packet(&sess, &gr, sizeof(gr));

        printf("[ground] 자원 %d client %d가 주움\n", g.m_id, s->m_id);
        add_item(s, g.m_content.m_item, g.m_content.m_value);
        it = g_ground_items.erase(it);
    }
}

// 지형이 바뀐 곳 근처의 떨어진 자원을 다시 바닥에 맞추고, 움직인 것만 같은 id로 다시 보낸다
// g_player_lock을 잡은 상태에서 부를 것
void resnap_ground_items(V3 center, float radius)
{
    const float reach = radius + 100.f;
    for (auto& [id, g] : g_ground_items)
    {
        const V3 d = g.m_pos - center;
        if (dot(d, d) > reach * reach) continue;

        V3 p = g.m_pos;
        if (!snap_to_ground(p.x, p.y, p.z)) continue;
        const V3 moved = p - g.m_pos;
        if (dot(moved, moved) < 1.f) continue;                     // 1cm도 안 움직였으면 안 보냄

        g.m_pos = p;
        const sc_packet_ground_item_add ga = make_ground_add(g);
        for (auto& [pid, sess] : g_players) send_packet(&sess, &ga, sizeof(ga));
    }
}

// g_player_lock을 안에서 잡는다
void send_ground_items(SESSION* s)
{
    std::lock_guard<std::mutex> lock(g_player_lock);
    for (const auto& [id, g] : g_ground_items)
    {
        const sc_packet_ground_item_add ga = make_ground_add(g);
        send_packet(s, &ga, sizeof(ga));
    }
}

void update_position(SESSION* me)
{
    sc_packet_player_position up;
    up.m_size = sizeof(up);
    up.m_type = PKT_S2C_PLAYER_POSITION;
    up.m_id = me->m_id;
    up.m_x = me->m_x;
    up.m_y = me->m_y;
    up.m_z = me->m_z;
    up.m_pitch = me->m_pitch;
    up.m_yaw = me->m_yaw;
    up.m_roll = me->m_roll;

    {
        std::lock_guard<std::mutex> lock(g_player_lock);
        for (auto& [id, session] : g_players)
        {
            if (id == me->m_id) continue;
            send_packet(&session, &up, sizeof(up));
        }
    }
}

void add_player_notification(SESSION* p)
{
    sc_packet_add_player ap;
    ap.m_size = sizeof(ap);
    ap.m_type = PKT_S2C_ADD_PLAYER;
    ap.m_id = p->m_id;
    ap.m_visual = p->m_visual;
    ap.m_x = p->m_x;
    ap.m_y = p->m_y;
    ap.m_z = p->m_z;
    ap.m_pitch = p->m_pitch;
    ap.m_yaw = p->m_yaw;
    ap.m_roll = p->m_roll;

    {
        std::lock_guard<std::mutex> lock(g_player_lock);

        // 새로 들어온 애만 빼고 나머지한테 새로 들어온 애 정보 보내기
        for (auto& [id, session] : g_players)
        {
            if (id == p->m_id)
            {
                continue;
            }
            send_packet(&session, &ap, sizeof(sc_packet_add_player));

            std::lock_guard<std::mutex> console_lock(g_console_lock);
            std::cout << "[server] notified client " << id << " about new player " << p->m_id << "\n";
        }

        // 새로 들어온 애한테 나머지 애들 정보 보내주기
        for (auto& [id, session] : g_players)
        {
            if (id == p->m_id)
            {
                continue;
            }

            sc_packet_add_player add;
            add.m_size = sizeof(add);
            add.m_type = PKT_S2C_ADD_PLAYER;
            add.m_id = session.m_id;
            add.m_visual = session.m_visual;
            add.m_x = session.m_x;
            add.m_y = session.m_y;
            add.m_z = session.m_z;

            send_packet(p, &add, sizeof(add));

            std::lock_guard<std::mutex> console_lock(g_console_lock);
            std::cout << "[server] sent existing player " << id << " info to new client " << p->m_id << "\n";
        }
    }
}