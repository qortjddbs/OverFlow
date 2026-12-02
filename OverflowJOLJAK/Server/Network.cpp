#include "Network.h"
#include "Player.h"
#include "Terrain.h"
#include "Resource.h"
#include "Module.h"
#include "Monster.h"

void error_display(const char* msg, int err_no)
{
    std::lock_guard<std::mutex> lock(g_console_lock);
    std::cerr << "[error] " << msg << " : " << err_no << "\n";  // std::cout과 같이 콘솔에 출력하는데, 버퍼링 없이 즉시 출력.
}

// std::thread::hardware_concurrency()는 하이퍼스레딩까지 포함한 "논리 프로세서" 수를
// 돌려준다. "물리 코어" 수만 세려면 표준 C++에는 방법이 없어서, Win32 API로 직접 세야 한다. (나중에 보기)
unsigned int get_physical_core_count()
{
    DWORD len = 0;
    GetLogicalProcessorInformation(nullptr, &len); // 필요한 버퍼 크기만 먼저 물어본다

    if (GetLastError() != ERROR_INSUFFICIENT_BUFFER || len == 0)
    {
        return std::thread::hardware_concurrency(); // 실패하면 논리 코어 수로 대체
    }

    std::vector<SYSTEM_LOGICAL_PROCESSOR_INFORMATION> info(len / sizeof(SYSTEM_LOGICAL_PROCESSOR_INFORMATION));
    if (!GetLogicalProcessorInformation(info.data(), &len))
    {
        return std::thread::hardware_concurrency();
    }

    unsigned int core_count = 0;
    for (const auto& e : info)
    {
        if (e.Relationship == RelationProcessorCore)
        {
            ++core_count; // 이 엔트리 하나 = 물리 코어 하나 (하이퍼스레딩 여부와 무관)
        }
    }
    return core_count;
}

// 다음 recv 예약하는 함수 (OS 커널에 비동기로 예약)
static bool post_recv(SESSION* p)
{
    ZeroMemory(&p->m_recv_over.m_wsaOver, sizeof(WSAOVERLAPPED));
    p->m_recv_over.m_wsaBuf.buf = p->m_recv_over.m_netbuf;
    p->m_recv_over.m_wsaBuf.len = MAX_BUF_SIZE;
    p->m_recv_over.m_Operation = OP_RECV;

    DWORD recv_bytes = 0;
    DWORD flags = 0;
    int ret = WSARecv(p->m_s, &p->m_recv_over.m_wsaBuf, 1, &recv_bytes, &flags,
        &p->m_recv_over.m_wsaOver, nullptr);    // 이게 본체 (이 함수의 존재 이유)

    if (ret == SOCKET_ERROR && WSAGetLastError() != WSA_IO_PENDING)
    {
        error_display("WSARecv", WSAGetLastError());
        return false;
    }
    return true;
}

bool send_packet(SESSION* target, const void* pkt, int size)
{
    const char* packet = reinterpret_cast<const char*>(pkt);

    int total_sent = 0;
    while (total_sent < size)
    {
        int ret = send(target->m_s, packet + total_sent, size - total_sent, 0);
        if (ret == SOCKET_ERROR)
        {
            error_display("send", WSAGetLastError());
            return false;
        }
        total_sent += ret;
    }
    return true;
}

// g_player_lock을 잠그고 g_players에서 클라이언트를 지운다
static void disconnect(int id)
{
    std::lock_guard<std::mutex> lock(g_player_lock);
    auto it = g_players.find(id);
    if (it != g_players.end())
    {
        closesocket(it->second.m_s);
        {
            std::lock_guard<std::mutex> lock(g_console_lock);
            std::cout << "[server] client " << it->second.m_id << " (" << it->second.m_addr << ") disconnected\n";
        }

        sc_packet_remove_player rp;
        rp.m_size = sizeof(rp);
        rp.m_type = PKT_S2C_REMOVE_PLAYER;
        rp.m_id = id;

        for (auto& [myId, session] : g_players)
        {
            if (id == myId) continue;
            send_packet(&session, &rp, sizeof(rp));
        }

        for (auto& [myId, session] : g_players)
        {
            if (id == myId) continue;
            send_packet(&session, &rp, sizeof(rp));
        }

        release_held_object(&it->second);   // 잡고 있던 시설을 내려놓고 알린다 (지우기 전에)

        g_players.erase(it);
    }
}

// TCP 패킷 재조립
// 받은 데이터를 패킷 단위로 잘라서 처리한다.
// 크기가 말이 안 되는 패킷이 오면 false (부른 쪽에서 연결을 끊을 것)
static bool process_packet(SESSION* p, int bytes_transferred)
{
    // memcpy (복사받을 곳 - 포인터, 복사할 곳 - 포인터, 복사할 데이터의 길이)
    memcpy(p->m_prev_buf + p->m_prev_size, p->m_recv_over.m_netbuf, bytes_transferred);
    int data_size = p->m_prev_size + bytes_transferred;     // 지금까지 들어온 데이터 크기

    char* ptr = p->m_prev_buf;
    while (data_size >= HEADER_SIZE)
    {
        PACKET_HEADER* header = reinterpret_cast<PACKET_HEADER*>(ptr);
        // 크기 검사: 헤더보다 작거나(0 포함) 받을 수 있는 최대보다 크면 잘못된 패킷
        if (header->m_size < HEADER_SIZE || header->m_size > MAX_PACKET_SIZE)
        {
            printf("[server] 잘못된 패킷 크기 %d (type=%d), client %d 연결 끊음\n",
                header->m_size, header->m_type, p->m_id);
            fflush(stdout);
            return false;
        }
        if (data_size < header->m_size)
        {
            break; // 더 올게 남았을 때
        }

        switch (header->m_type)     // 실제 처리작업
        {
        case PKT_C2S_PLAYER_MOVE:
        {
            cs_packet_player_move* pkt = reinterpret_cast<cs_packet_player_move*>(ptr);
            p->m_x = pkt->m_x;
            p->m_y = pkt->m_y;
            p->m_z = pkt->m_z;
            p->m_pitch = pkt->m_pitch;
            p->m_yaw = pkt->m_yaw;
            p->m_roll = pkt->m_roll;

            update_position(p);
            {
                std::lock_guard<std::mutex> lock(g_player_lock);
                pickup_ground_items(p);
            }

            std::lock_guard<std::mutex> lock(g_console_lock);
            //std::cout << "[client " << p->m_id << "] pos = (" << p->m_x << ", " << p->m_y << ", " << p->m_z << ")\n";
            break;
        }
        case PKT_C2S_PLAYER_ATTACK:
        {
            cs_packet_player_attack* pkt = reinterpret_cast<cs_packet_player_attack*>(ptr);
            std::cout << "[attack pkt] origin=(" << pkt->m_origin_x << "," << pkt->m_origin_y << "," << pkt->m_origin_z
                << ") dir=(" << pkt->m_dir_x << "," << pkt->m_dir_y << "," << pkt->m_dir_z << ")\n";   // 임시
            handle_player_attack(p, pkt);
            break;
        }
        case PKT_C2S_FIRE:
        {
            cs_packet_player_fire* pkt = reinterpret_cast<cs_packet_player_fire*>(ptr);
            broadcast_fire_event(p, pkt);
            break;
        }
        case PKT_C2S_DIG:
        {
            cs_packet_dig* pkt = reinterpret_cast<cs_packet_dig*>(ptr);
            broadcast_terrain_dig(p, pkt);
            break;
        }
        case PKT_C2S_BUILD:
        {
            cs_packet_build* pkt = reinterpret_cast<cs_packet_build*>(ptr);
            broadcast_terrain_build(p, pkt);
            break;
        }
        case PKT_C2S_TERRAIN_EDIT:
        {
            cs_packet_terrain_edit* pkt = reinterpret_cast<cs_packet_terrain_edit*>(ptr);
            handle_terrain_edit(p, pkt);
            break;
        }
        case PKT_C2S_CRAFT:
        {
            cs_packet_craft* pkt = reinterpret_cast<cs_packet_craft*>(ptr);
            handle_craft(p, pkt);
            break;
        }
        case PKT_C2S_OBJECT_GRAB:                                       
        {
            handle_object_grab(p, reinterpret_cast<cs_packet_object_grab*>(ptr));
            break;
        }
        case PKT_C2S_OBJECT_DRAG:                                      
        {
            handle_object_drag(p, reinterpret_cast<cs_packet_object_drag*>(ptr));
            break;
        }
        case PKT_C2S_CABLE_GRAB:
        {
            handle_cable_grab(p, reinterpret_cast<cs_packet_cable_grab*>(ptr));
            break;
        }
        case PKT_C2S_CABLE_DRAG:
        {
            handle_cable_drag(p, reinterpret_cast<cs_packet_cable_drag*>(ptr));
            break;
        }
        case PKT_C2S_CABLE_RELEASE:
        {
            handle_cable_release(p, reinterpret_cast<cs_packet_cable_release*>(ptr));
            break;
        }
        case PKT_C2S_CRAFT_CANCEL:
        {
            cs_packet_craft_cancel* pkt = reinterpret_cast<cs_packet_craft_cancel*>(ptr);
            handle_craft_cancel(p, pkt);
            break;
        }
        case PKT_C2S_ITEM_MOVE:
        {
            cs_packet_item_move* pkt = reinterpret_cast<cs_packet_item_move*>(ptr);
            handle_item_move(p, pkt);
            break;
        }
        default:
            break; // 모르는 타입은 일단 무시
        }

        ptr += header->m_size;          // 처리한 만큼 포인터 뒤로 옮기기
        data_size -= header->m_size;    // 처리한 만큼 남아있는 데이터 크기에서 빼기
    }

    // 패킷 처리하고 남은 자투리는 버퍼 맨 앞으로 옮겨서 다음 recv를 기다림
    if (data_size > 0)
    {
        memcpy(p->m_prev_buf, ptr, data_size);
    }
    p->m_prev_size = data_size;

    return true;
}

void worker_thread()
{
    while (true)
    {
        DWORD bytes_transferred = 0;
        ULONG_PTR key = 0;
        WSAOVERLAPPED* over = nullptr;

        // 처리할 게 있으면 처리 (worker_thread의 본체)
        // main의 PQCS와 연계 (nullptr을 읽으면 종료되게끔)
        BOOL ret = GetQueuedCompletionStatus(g_h_iocp, &bytes_transferred, &key, &over, INFINITE);
        if (over == nullptr)
        {
            break; // main()에서 넣어준 종료 신호
        }

        SESSION* p = reinterpret_cast<SESSION*>(key);

        if (!ret || bytes_transferred == 0)
        {
            disconnect(p->m_id);
            continue;
        }

        if (!process_packet(p, bytes_transferred))      // 잘못된 패킷이면 끊기
        {
            disconnect(p->m_id);
            continue;
        }

        if (!post_recv(p))
        {
            disconnect(p->m_id);
        }
    }
}

// accept는 일단 블로킹으로
void accept_loop()
{
    while (true)
    {
        sockaddr_in client_addr{};
        int addr_len = sizeof(client_addr);
        SOCKET c_socket = accept(g_s_listen, reinterpret_cast<sockaddr*>(&client_addr), &addr_len);     // 여기서 블로킹
        if (c_socket == INVALID_SOCKET)
        {
            continue;
        }

        // TCP_NODELAY 옵션 켜기 (Nagle 알고리즘 끄기)
        BOOL no_delay = TRUE;
        setsockopt(c_socket, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&no_delay), sizeof(no_delay));

        char addr_str[INET_ADDRSTRLEN] = {};
        inet_ntop(AF_INET, &client_addr.sin_addr, addr_str, sizeof(addr_str));      // inet_ntop -> 소켓에 저장된 IP주소를 문자열로 바꿔주는 함수

        int id = g_next_id.fetch_add(1);        // id 발급 (fetch_add는 더하기 전 값을 반환함)

        g_player_lock.lock();
        SESSION& s = g_players[id];
        s.m_id = id;
        s.m_s = c_socket;
        s.m_addr = std::string(addr_str) + ":" + std::to_string(ntohs(client_addr.sin_port));
        SESSION* p = &s;
        g_player_lock.unlock();

        CreateIoCompletionPort(reinterpret_cast<HANDLE>(c_socket), g_h_iocp, reinterpret_cast<ULONG_PTR>(p), 0);

        {
            std::lock_guard<std::mutex> lock(g_console_lock);
            std::cout << "[server] client " << p->m_id << " connected from " << p->m_addr << "\n";
        }

        if (!post_recv(p))
        {
            disconnect(id);
            continue;
        }

        sc_packet_your_id yi;
        yi.m_size = sizeof(yi);
        yi.m_type = PKT_S2C_YOUR_ID;
        yi.m_id = p->m_id;
        send_packet(p, &yi, sizeof(yi));

        add_player_notification(p);
        send_monster_list(p);
        send_deposit_list(p);
        send_object_list(p);
        send_ground_items(p);
        send_inventory(p);
        send_terrain_edit_list(p);
    }
}