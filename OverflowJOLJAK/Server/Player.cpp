#include "Player.h"
#include "Network.h"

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

// 인벤토리를 바꾸고 본인에게 알린다. 반드시 g_player_lock을 잡은 상태에서 부를 것
void change_item(SESSION* s, unsigned char item, int delta)
{
    s->m_inventory[item] += delta;

    sc_packet_item_change ic{};
    ic.m_size = sizeof(ic);
    ic.m_type = PKT_S2C_ITEM_CHANGE;
    ic.m_item = item;
    ic.m_delta = delta;
    ic.m_total = s->m_inventory[item];
    send_packet(s, &ic, sizeof(ic));

    printf("[item] client %d item=%d %+d (총 %d)\n", s->m_id, item, delta, ic.m_total);
    fflush(stdout);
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