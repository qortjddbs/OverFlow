#include "Terrain.h"
#include "Network.h"
#include "Player.h"
#include "Resource.h"

// 클라가 RemoveSphere/AddSphere 에 쓰는 반경(cm)과 같게 맞출 것
constexpr float EDIT_RADIUS_CM = 300.f;

static void server_apply_edit(unsigned char op, float x, float y, float z)
{
    printf("[terrain] 받음 %s (%.1f, %.1f, %.1f) 계산 시작...\n",
        op == 0 ? "DIG" : "BUILD", x, y, z);
    fflush(stdout);

    const auto t0 = std::chrono::steady_clock::now();

    FEditResult R;
    const bool bChanged = g_field.ApplyEdit(op, x, y, z, EDIT_RADIUS_CM,
        [&](const FEditResult& In) { R = In; });

    const double ms = std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - t0).count();

    const int vx = (int)std::floor(x / 100.f), vy = (int)std::floor(y / 100.f), vz = (int)std::floor(z / 100.f);
    printf("[terrain] 완료 %.0fms  changed=%d seq=%u touched=%d  center=%.3f  edited_chunks=%zu\n",
        ms, bChanged, R.Seq, R.NumTouched,
        g_field.Value(vx, vy, vz), g_field.NumEditedChunks());
    fflush(stdout);
}

void TestPlanet()
{
    FPlanetGen Gen("../Config/Planet.cfg");

    if (!Gen.Ok())
    {
        printf("설정 로드 실패: %s\n", Gen.Error().c_str());
        return;
    }

    printf("Radius = %.1f\n", Gen.Radius());
    printf("(-805, 626, 9961) = %.6f  (-0.19 근처 기대)\n", Gen.Value(-805, 626, 9961));
    printf("(-805, 626, 9962) = %.6f  ( 0.79 근처 기대)\n", Gen.Value(-805, 626, 9962));
    fflush(stdout);
}

constexpr float MAX_EDIT_REACH_CM = 2000.f;   // 플레이어에서 편집 지점까지 최대 거리 (20m)
constexpr float CHAR_RADIUS_CM = 45.f;   // 캡슐 반지름 (클라 설정과 맞출 것)
constexpr float CHAR_HALF_HEIGHT_CM = 90.f;   // 캡슐 반높이

// 점 P 에서 선분 AB 까지 거리의 제곱
static float dist_sq_point_segment(float px, float py, float pz,
    float ax, float ay, float az,
    float bx, float by, float bz)
{
    const float abx = bx - ax, aby = by - ay, abz = bz - az;
    const float apx = px - ax, apy = py - ay, apz = pz - az;
    const float len2 = abx * abx + aby * aby + abz * abz;
    float t = len2 > 0.f ? (apx * abx + apy * aby + apz * abz) / len2 : 0.f;
    t = t < 0.f ? 0.f : (t > 1.f ? 1.f : t);
    const float dx = apx - abx * t, dy = apy - aby * t, dz = apz - abz * t;
    return dx * dx + dy * dy + dz * dz;
}

// 쌓을 구가 어떤 플레이어 캡슐과 겹치는가
static bool is_build_blocked(float cx, float cy, float cz, float radius)
{
    std::lock_guard<std::mutex> lock(g_player_lock);
    for (auto& [id, s] : g_players)
    {
        // 구체 행성: 캡슐의 "위" 는 행성 중심에서 바깥 방향
        const float len = std::sqrt(s.m_x * s.m_x + s.m_y * s.m_y + s.m_z * s.m_z);
        if (len < 1.f) continue;
        const float ux = s.m_x / len, uy = s.m_y / len, uz = s.m_z / len;
        const float h = CHAR_HALF_HEIGHT_CM - CHAR_RADIUS_CM;   // 캡슐 중심선 반길이

        const float d2 = dist_sq_point_segment(cx, cy, cz,
            s.m_x - ux * h, s.m_y - uy * h, s.m_z - uz * h,
            s.m_x + ux * h, s.m_y + uy * h, s.m_z + uz * h);

        const float limit = radius + CHAR_RADIUS_CM;
        if (d2 < limit * limit) return true;
    }
    return false;
}

void handle_terrain_edit(SESSION* editor, const cs_packet_terrain_edit* pkt)
{
    // 파기/쌓기 속도 제한: 클라를 고쳐서 초당 수십 번 보내도 흙을 더 못 가져가게
    {
        const auto now = std::chrono::steady_clock::now();
        if (now - editor->m_last_dig_time < std::chrono::milliseconds(DIG_MIN_INTERVAL_MS))
            return;
        editor->m_last_dig_time = now;
    }

    // 검증: 너무 먼 곳을 파려고 하면 거부 (치팅 방지)
    const float dx = pkt->m_x - editor->m_x;
    const float dy = pkt->m_y - editor->m_y;
    const float dz = pkt->m_z - editor->m_z;
    if (dx * dx + dy * dy + dz * dz > MAX_EDIT_REACH_CM * MAX_EDIT_REACH_CM)
    {
        printf("[terrain] 거부: 사거리 밖 (client %d)\n", editor->m_id);
        fflush(stdout);
        return;
    }
    // 쌓기: 캐릭터와 겹치면 거부 (땅이 캐릭터를 덮어버리는 것 방지)
    if (pkt->m_op == 1 && is_build_blocked(pkt->m_x, pkt->m_y, pkt->m_z, pkt->m_radius))
    {
        printf("[terrain] 거부: 캐릭터와 겹침\n"); fflush(stdout);
        return;
    }
    // 쌓기: 흙이 부족하면 거부
    if (pkt->m_op == 1)
    {
        std::lock_guard<std::mutex> lock(g_player_lock);
        if (editor->m_inventory[ITEM_SOIL] <= 0)
        {
            printf("[terrain] 거부: 흙 부족 (client %d)\n", editor->m_id); fflush(stdout);
            return;
        }
    }

    // 이 락이 "편집 순서 = 방송 순서"를 보장한다
    // 두 사람이 동시에 파도 모든 클라가 같은 순서로 받는다
    std::lock_guard<std::mutex> ol(g_edit_order_lock);

    // 서버가 자기 지형에 먼저 적용하고 버전을 매긴다
    FEditResult R;
    const bool bChanged = g_field.ApplyEdit(pkt->m_op, pkt->m_x, pkt->m_y, pkt->m_z, pkt->m_radius,
        [&](const FEditResult& In) { R = In; });

    printf("[terrain] %s changed=%d seq=%u touched=%d m3=%.3f\n",
        pkt->m_op == 0 ? "DIG" : "BUILD", bChanged, R.Seq, R.NumTouched, R.ChangedSum / (2.0 * VoxelEdit::QMAX));
    fflush(stdout);

    if (pkt->m_op == 0)     // 파기일 때만: 방금 판 결과로 드러난 자원 흡수
        absorb_pieces(editor, pkt->m_x, pkt->m_y, pkt->m_z, pkt->m_radius);

    if (!bChanged) return;   // 허공을 팠다든지 해서 바뀐 게 없으면 보낼 것도 없음

    // 방송 패킷 만들기
    sc_packet_terrain_edit out{};
    out.m_size = sizeof(out);
    out.m_type = PKT_S2C_TERRAIN_EDIT;
    out.m_op = R.Op;
    out.m_x = R.Cx;          // 받은 좌표 그대로 (재계산하면 비트가 달라질 수 있음)
    out.m_y = R.Cy;
    out.m_z = R.Cz;
    out.m_radius = R.Radius;
    out.m_seq = R.Seq;
    out.m_num_touched = static_cast<unsigned char>(R.NumTouched);
    for (int i = 0; i < R.NumTouched; ++i)
    {
        out.m_touched[i].m_kx = R.Keys[i].x;
        out.m_touched[i].m_ky = R.Keys[i].y;
        out.m_touched[i].m_kz = R.Keys[i].z;
        out.m_touched[i].m_version = R.Versions[i];
    }

    // 본인 포함 전원에게 전송
    std::lock_guard<std::mutex> lock(g_player_lock);
    for (auto& [id, session] : g_players)
    {
        send_packet(&session, &out, sizeof(out));
        FVoxelField::TrackEditSent(R, session.m_terrain);   // 이 클라가 받은 버전 기록
    }

    // 흙 게이지: 파면 깎인 양만큼 채우고, 쌓으면 쌓은 양만큼 뺌
    const double units = R.ChangedSum / (2.0 * VoxelEdit::QMAX) * SOIL_UNITS_PER_M3;
    int& soil = editor->m_inventory[ITEM_SOIL];

    if (pkt->m_op == 0)
    {
        editor->m_item_frac[ITEM_SOIL] += units;
        const int whole = static_cast<int>(editor->m_item_frac[ITEM_SOIL]);        // 정수 부분만 지급
        editor->m_item_frac[ITEM_SOIL] -= whole;                                   // 남은 소수는 통에 남김

        const int give = (std::min)(whole, SOIL_CAPACITY - soil);       // 통이 차면 넘친 흙은 버림
        if (give > 0) change_item(editor, ITEM_SOIL, +give);
    }
    else
    {
        const int cost = (std::min)(static_cast<int>(std::ceil(units)), soil);       // 올림, 가진 것 이상은 못 뺌
        if (cost > 0) change_item(editor, ITEM_SOIL, -cost);
    }
}

void broadcast_terrain_dig(SESSION* editor, const cs_packet_dig* pkt)
{
    {
        std::lock_guard<std::mutex> ol(g_edit_order_lock);
        server_apply_edit(0, pkt->m_x, pkt->m_y, pkt->m_z);
    }

    TERRAIN_EDIT td;
    td.m_edit_type = DIG;
    td.m_x = pkt->m_x;
    td.m_y = pkt->m_y;
    td.m_z = pkt->m_z;
    {
        std::lock_guard<std::mutex> lock(g_terrain_lock);
        g_terrain_edits.push_back(td);
    }

    sc_packet_dig pd;
    pd.m_size = sizeof(pd);
    pd.m_type = PKT_S2C_DIG;
    pd.m_x = pkt->m_x;
    pd.m_y = pkt->m_y;
    pd.m_z = pkt->m_z;

    std::lock_guard<std::mutex> lock(g_player_lock);
    for (auto& [id, session] : g_players)
    {
        if (id == editor->m_id) continue;   // 본인 제외(로컬에서 이미 실행됨)
        send_packet(&session, &pd, sizeof(pd));
    }
}

void broadcast_terrain_build(SESSION* editor, const cs_packet_build* pkt)
{
    {
        std::lock_guard<std::mutex> ol(g_edit_order_lock);
        server_apply_edit(1, pkt->m_x, pkt->m_y, pkt->m_z);
    }

    TERRAIN_EDIT td;
    td.m_edit_type = BUILD;
    td.m_x = pkt->m_x;
    td.m_y = pkt->m_y;
    td.m_z = pkt->m_z;
    {
        std::lock_guard<std::mutex> lock(g_terrain_lock);
        g_terrain_edits.push_back(td);
    }

    sc_packet_build pb;
    pb.m_size = sizeof(pb);
    pb.m_type = PKT_S2C_BUILD;
    pb.m_x = pkt->m_x;
    pb.m_y = pkt->m_y;
    pb.m_z = pkt->m_z;

    std::lock_guard<std::mutex> lock(g_player_lock);
    for (auto& [id, session] : g_players)
    {
        if (id == editor->m_id) continue;   // 본인 제외(로컬에서 이미 실행됨)
        send_packet(&session, &pb, sizeof(pb));
    }
}

void send_terrain_edit_list(SESSION* p)
{
    sc_packet_dig pd;
    sc_packet_build pb;

    std::lock_guard<std::mutex> lock(g_terrain_lock);

    for (auto& te : g_terrain_edits)
    {
        switch (te.m_edit_type)
        {
        case DIG:
        {
            pd.m_size = sizeof(pd);
            pd.m_type = PKT_S2C_DIG;
            pd.m_x = te.m_x;
            pd.m_y = te.m_y;
            pd.m_z = te.m_z;

            send_packet(p, &pd, sizeof(pd));
            break;
        }
        case BUILD:
        {
            pb.m_size = sizeof(pb);
            pb.m_type = PKT_S2C_BUILD;
            pb.m_x = te.m_x;
            pb.m_y = te.m_y;
            pb.m_z = te.m_z;

            send_packet(p, &pb, sizeof(pb));
            break;
        }
        }
    }
}

// ===================== 몬스터 중력 =====================

// 그 위치의 지형 값. 음수 = 땅속, 양수 = 공중, 0 = 딱 땅 표면.
// 서버 지형은 1m 칸마다 값이 하나씩 있어서, 칸 사이에 있는 위치는
// 둘러싼 8칸의 값을 거리에 따라 섞어서 구한다. (클라가 땅을 매끈하게 그리는 것과 같은 원리)
float ground_value(float x, float y, float z)
// 어떤 위치가 땅속인지 공중인지 알려줘요. 지형 정보는 1m 칸마다 하나씩 있어요. 
// 그래서 칸 사이 위치는 둘러싼 8칸 값을 거리에 따라 섞어서 구해요. 이렇게 해야 몬스터가 1m 계단처럼 툭툭 움직이지 않아요.
{
    // cm -> 칸
    const double fx = x / VoxelEdit::VOXEL_SIZE;
    const double fy = y / VoxelEdit::VOXEL_SIZE;
    const double fz = z / VoxelEdit::VOXEL_SIZE;
    const int ix = static_cast<int>(std::floor(fx));
    const int iy = static_cast<int>(std::floor(fy));
    const int iz = static_cast<int>(std::floor(fz));
    const float tx = static_cast<float>(fx - ix);
    const float ty = static_cast<float>(fy - iy);
    const float tz = static_cast<float>(fz - iz);

    auto mix = [](float a, float b, float t) { return a + (b - a) * t; };

    const float lower = mix(mix(g_field.Value(ix, iy, iz), g_field.Value(ix + 1, iy, iz), tx),
        mix(g_field.Value(ix, iy + 1, iz), g_field.Value(ix + 1, iy + 1, iz), tx), ty);
    const float upper = mix(mix(g_field.Value(ix, iy, iz + 1), g_field.Value(ix + 1, iy, iz + 1), tx),
        mix(g_field.Value(ix, iy + 1, iz + 1), g_field.Value(ix + 1, iy + 1, iz + 1), tx), ty);
    return mix(lower, upper, tz);
}

// (x,y,z)에서 (dx,dy,dz) 방향으로 최대 max_dist(cm)까지 가면서 땅 표면을 찾는다.
// 시작점이 공중이면 "땅이 시작되는 곳", 땅속이면 "공중이 시작되는 곳"을 찾는다.
// 찾으면 true를 돌려주고 표면 위치를 out_x/y/z에 넣는다.
bool find_surface(float x, float y, float z, float dx, float dy, float dz, float max_dist,
    float& out_x, float& out_y, float& out_z)
    // 한 방향으로 1m씩 가보면서 땅 표면을 찾아요.
{
    float prev_v = ground_value(x, y, z);
    const bool start_in_ground = prev_v < 0.f;
    float prev_d = 0.f;

    while (prev_d < max_dist)
    {
        const float d = (std::min)(prev_d + GROUND_PROBE_STEP_CM, max_dist);
        const float v = ground_value(x + dx * d, y + dy * d, z + dz * d);

        if ((v < 0.f) != start_in_ground)
        {
            // 두 점 사이에서 값이 0이 되는 지점 = 땅 표면
            const float s = prev_d + (d - prev_d) * (prev_v / (prev_v - v));
            out_x = x + dx * s;
            out_y = y + dy * s;
            out_z = z + dz * s;
            return true;
        }
        prev_d = d;
        prev_v = v;
    }
    return false;
}

// 위치를 그 방향의 땅 표면으로 옮긴다 (높은 곳에서 중심 방향으로 내려오며 첫 땅). 못 찾으면 false
bool snap_to_ground(float& x, float& y, float& z)
{
    const float len = std::sqrt(x * x + y * y + z * z);
    if (len < 1.f) return false;
    const float ux = x / len, uy = y / len, uz = z / len;

    const float planet_r = static_cast<float>(g_planet.Radius() * VoxelEdit::VOXEL_SIZE);
    const float top = planet_r * 1.2f;
    return find_surface(ux * top, uy * top, uz * top, -ux, -uy, -uz, planet_r * 0.4f, x, y, z);
}