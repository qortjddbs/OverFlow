#include "Resource.h"
#include "Network.h"
#include "Player.h"
#include "Terrain.h"

// 자원 배치 전용 무작위 생성기
// 기존 rand()는 srand(time)으로 매번 바뀌고 몬스터와도 섞이므로 따로 둔다
// 고정 시드라서 서버를 켤 때마다 같은 배치가 나온다
// 주의: 여러 쓰레드에서 동시에 쓰면 안 된다. 서버 시작 시 배치에서만 쓸 것
std::mt19937 g_resource_rng(RESOURCE_SEED);

// min 이상 max 이하의 실수 하나
static float resource_rand_float(float min, float max)
{
    std::uniform_real_distribution<float> dist(min, max);
    return dist(g_resource_rng);
}

// min 이상 max 이하의 정수 하나 (max도 포함)
static int resource_rand_int(int min, int max)
{
    std::uniform_int_distribution<int> dist(min, max);
    return dist(g_resource_rng);
}

// 자원 몸통의 중심 (기준점은 바닥 중앙이라, 그 자원의 위쪽 방향으로 반높이만큼 올림)
static V3 piece_center(const DEPOSIT_PIECE& p)
{
    return p.P + p.Z * (RESIN_PIVOT_TO_CENTER_Z * DEPOSIT_PIECE_BASE_SCALE * p.sz);
}

// 이 자원을 먹으면 오르는 게이지 (큰 자원일수록 많이, 부피^0.6 으로 완만하게)
static float piece_gauge(const DEPOSIT_PIECE& p)
{
    return PIECE_GAUGE_BASE * std::pow(p.sx * p.sy * p.sz, PIECE_GAUGE_EXP);
}

// 자원 상자 안쪽 14곳(면 중심 6 + 꼭짓점 8)이 전부 공기면 "다 드러남"
static bool is_piece_exposed(const DEPOSIT_PIECE& p)
{
    const V3 Y = cross(p.Z, p.X);
    const V3 C = piece_center(p);
    const float k = DEPOSIT_PIECE_BASE_SCALE * PIECE_EXPOSE_INSET;
    const float hx = RESIN_HALF_X * k * p.sx;       // 검사 상자의 반폭 (실제 크기의 70%)
    const float hy = RESIN_HALF_Y * k * p.sy;
    const float hz = RESIN_HALF_Z * k * p.sz;

    static const float pts[14][3] = {
        { 1, 0, 0 },{ -1, 0, 0 },{ 0, 1, 0 },{ 0, -1, 0 },{ 0, 0, 1 },{ 0, 0, -1 },       // 면 중심 6곳
        { 1, 1, 1 },{ 1, 1, -1 },{ 1, -1, 1 },{ 1, -1, -1 },                         // 꼭짓점 8곳
        { -1, 1, 1 },{ -1, 1, -1 },{ -1, -1, 1 },{ -1, -1, -1 } };

    for (const auto& t : pts)
    {
        const V3 s = C + p.X * (t[0] * hx) + Y * (t[1] * hy) + p.Z * (t[2] * hz);
        if (ground_value(s.x, s.y, s.z) < 0.f) return false;   // 하나라도 땅속이면 아직 묻혀 있음
    }
    return true;
}

// 파는 구(cx, cy, cz, radius) 안에 있고 다 드러난 자원을 전부 빨아들인다.
// 모두에게 흡수를 알리고, 판 사람의 게이지를 올려서 넘치면 아이템을 지급한다.
// g_deposit_lock, g_player_lock을 안에서 차례로 잡으므로, 두 잠금을 잡지 않은 상태에서 부를 것
void absorb_pieces(SESSION* editor, float cx, float cy, float cz, float radius)
{
    struct Absorb { int dep; int piece; unsigned char item; float gauge; };   // 이번에 먹은 자원 기록
    std::vector<Absorb> got;
    const V3 dig{ cx, cy, cz };

    // 자원 무리 잠금 안에서: 먹을 자원 찾기, 먹힘 표시, 빈 자원 무리 삭제
    {
        std::lock_guard<std::mutex> lock(g_deposit_lock);
        for (auto it = g_deposits.begin(); it != g_deposits.end(); )
        {
            DEPOSIT& d = *it;
            const float reach = radius + DEPOSIT_CLUSTER_RADIUS + 100.f;
            const V3 dc = d.m_center - dig;
            if (dot(dc, dc) > reach * reach) { ++it; continue; }   // 자원 무리 단위로 먼저 거르기 (멀면 그 안의 자원은 안 봄)

            int alive = 0;
            for (int i = 0; i < static_cast<int>(d.m_pieces.size()); ++i)
            {
                DEPOSIT_PIECE& p = d.m_pieces[i];
                if (!p.alive) continue;

                const V3 off = piece_center(p) - dig;
                if (dot(off, off) <= radius * radius && is_piece_exposed(p))
                {
                    p.alive = false;
                    got.push_back({ d.m_id, i, d.m_item, piece_gauge(p) });
                }
                else ++alive;
            }

            if (alive == 0) it = g_deposits.erase(it);   // 다 먹은 자원 무리는 삭제
            else ++it;
        }
    }

    if (got.empty()) return;

    // 플레이어 잠금 안에서: 흡수 알림, 게이지, 아이템 지급
    std::lock_guard<std::mutex> lock(g_player_lock);
    bool touched[ITEM_COUNT] = {};      // 이번에 게이지가 바뀐 아이템

    for (const Absorb& a : got)
    {
        sc_packet_piece_absorb pa{};
        pa.m_size = sizeof(pa);
        pa.m_type = PKT_S2C_PIECE_ABSORB;
        pa.m_deposit_id = a.dep;
        pa.m_piece = static_cast<unsigned char>(a.piece);
        pa.m_player_id = editor->m_id;
        for (auto& [id, session] : g_players) send_packet(&session, &pa, sizeof(pa));   // 본인 포함 전원

        editor->m_gauge[a.item] += a.gauge;
        touched[a.item] = true;

        printf("[deposit] client %d 자원 무리 %d 자원 %d 흡수 (item=%d, +%.1f)\n",
            editor->m_id, a.dep, a.piece, a.item, a.gauge);
    }

    // 게이지가 넘친 만큼 아이템 지급 (한 번에 여러 개도 가능, 남은 양은 이월)
    for (int item = 0; item < ITEM_COUNT; ++item)
    {
        if (!touched[item]) continue;

        int whole = 0;
        while (editor->m_gauge[item] >= GAUGE_MAX) { editor->m_gauge[item] -= GAUGE_MAX; ++whole; }
        for (int k = 0; k < whole; ++k) add_item(editor, static_cast<unsigned char>(item));

        sc_packet_gauge g{};
        g.m_size = sizeof(g);
        g.m_type = PKT_S2C_GAUGE;
        g.m_item = static_cast<unsigned char>(item);
        g.m_value = static_cast<int>(editor->m_gauge[item]);
        send_packet(editor, &g, sizeof(g));     // 게이지는 본인에게만
    }
    fflush(stdout);
}

// 접속한 클라에게 모든 자원 무리 정보(자원 위치·모양·생존 여부)를 보낸다
void send_deposit_list(SESSION* s)
{
    std::lock_guard<std::mutex> lock(g_deposit_lock);
    for (const DEPOSIT& d : g_deposits)
    {
        sc_packet_deposit_add da{};
        da.m_size = sizeof(da);
        da.m_type = PKT_S2C_DEPOSIT_ADD;
        da.m_id = d.m_id;
        da.m_item = d.m_item;
        da.m_count = static_cast<unsigned char>(d.m_pieces.size());

        for (size_t i = 0; i < d.m_pieces.size(); ++i)
        {
            const DEPOSIT_PIECE& p = d.m_pieces[i];
            deposit_piece_net& o = da.m_pieces[i];
            o.m_x = p.P.x;  o.m_y = p.P.y;  o.m_z = p.P.z;      // 기준점 (바닥 중앙)
            o.m_xx = p.X.x; o.m_xy = p.X.y; o.m_xz = p.X.z;     // 로컬 X축
            o.m_zx = p.Z.x; o.m_zy = p.Z.y; o.m_zz = p.Z.z;     // 로컬 Z축 (위)
            o.m_sx = p.sx;  o.m_sy = p.sy;  o.m_sz = p.sz;      // 축별 배율
            if (p.alive) da.m_alive_mask |= static_cast<unsigned short>(1u << i);        // i번 자원이 남아 있으면 i번 비트 켜기
        }
        send_packet(s, &da, sizeof(da));
    }
}

// 행성 위의 무작위 방향(길이 1)을 고르게 뽑는다.
// z(높이)로 띠를 고르고, theta(각도)로 그 띠 위의 위치를 고른다.
static void random_direction_on_sphere(float& out_x, float& out_y, float& out_z)
{
    const float z = resource_rand_float(-1.f, 1.f);                                         // 띠의 높이 (-1 = 남극, 1 = 북극)
    const float theta = resource_rand_float(0.f, 2.f * std::numbers::pi_v<float>);          // 띠 위의 각도 (라디안, 0 ~ 2π)
    const float r = std::sqrt(1.f - z * z);                                                 // 그 높이에서 자른 띠의 반지름

    out_x = r * std::cos(theta);
    out_y = r * std::sin(theta);
    out_z = z;
}

// 중심 방향(cx, cy, cz) 근처의 무작위 방향(길이 1)을 뽑는다.
// 중심에 작은 무작위 값을 더한 뒤 길이를 1로 되돌린다. 실제 행성에서 대략 spread_cm 안쪽으로 흩어진다.
static void jitter_direction(float cx, float cy, float cz, float spread_cm, float& out_x, float& out_y, float& out_z)
{
    const float planet_r = static_cast<float>(g_planet.Radius() * VoxelEdit::VOXEL_SIZE);   // 행성 반지름 (cm)
    const float offset_scale = spread_cm / planet_r;                                        // 흔들기 세기 (방향 공 기준. spread_cm을 행성 크기로 나눈 값)
    const float x = cx + resource_rand_float(-offset_scale, offset_scale);                  // 중심 + 무작위 값 (아직 길이가 1이 아님)
    const float y = cy + resource_rand_float(-offset_scale, offset_scale);
    const float z = cz + resource_rand_float(-offset_scale, offset_scale);
    const float len = std::sqrt(x * x + y * y + z * z);                                     // 위 x, y, z의 길이. 이걸로 나눠서 길이를 1로 맞춤

    out_x = x / len;
    out_y = y / len;
    out_z = z / len;
}

// 방향 dir의 땅 표면에 자원 무리 하나(자원 10~16개)를 만들어 g_deposits에 추가한다. 땅을 못 찾으면 추가하지 않고 false
// 반드시 g_deposit_lock을 잡은 상태에서 부를 것
static bool build_deposit(V3 dir, unsigned char item)
{
    const float planet_r = static_cast<float>(g_planet.Radius() * VoxelEdit::VOXEL_SIZE);   // 행성 반지름 (cm)

    // 자원 무리 중심 = 그 방향의 땅 표면
    V3 c = dir * planet_r;
    if (!snap_to_ground(c.x, c.y, c.z)) return false;

    DEPOSIT dep;
    dep.m_id = static_cast<int>(g_deposits.size()) + 1;     // 1부터 차례대로 (서버 시작 때만 만들어서 겹치지 않음)
    dep.m_item = item;
    dep.m_center = c;

    V3 c1, c2;                                              // 자원 무리 중심에서 땅과 나란한 두 방향
    tangent_basis(normalize(c), c1, c2);

    const int n = resource_rand_int(DEPOSIT_PIECES_MIN, DEPOSIT_PIECES_MAX);   // 이 자원 무리의 자원 수
    for (int i = 0; i < n; ++i)
    {
        // 자원 무리 안에서 자원 위치 (반경 DEPOSIT_CLUSTER_RADIUS 원 안에 고르게)
        const float a2 = resource_rand_float(0.f, 2.f * std::numbers::pi_v<float>);
        const float r2 = std::sqrt(resource_rand_float(0.f, 1.f)) * DEPOSIT_CLUSTER_RADIUS;
        V3 p = c + (c1 * cosf(a2) + c2 * sinf(a2)) * r2;
        if (!snap_to_ground(p.x, p.y, p.z)) continue;

        DEPOSIT_PIECE pc;
        pc.sx = resource_rand_float(PIECE_SCALE_MIN, PIECE_SCALE_MAX);
        pc.sy = resource_rand_float(PIECE_SCALE_MIN, PIECE_SCALE_MAX);
        pc.sz = resource_rand_float(PIECE_SCALE_MIN, PIECE_SCALE_MAX);

        // 방향: 그 자리의 "위"에서 조금 기울이고, 제자리에서 무작위로 돌림
        const V3 pu = normalize(p);
        V3 p1, p2;
        tangent_basis(pu, p1, p2);
        pc.Z = normalize(pu + p1 * resource_rand_float(-PIECE_TILT_MAX, PIECE_TILT_MAX)
            + p2 * resource_rand_float(-PIECE_TILT_MAX, PIECE_TILT_MAX));
        const float spin = resource_rand_float(0.f, 2.f * std::numbers::pi_v<float>);
        const V3 xr = p1 * cosf(spin) + p2 * sinf(spin);
        pc.X = normalize(xr - pc.Z * dot(xr, pc.Z));       // Z와 정확히 수직이 되게 보정

        // 무작위 깊이로 묻기 (높이의 0 ~ 60%. 항상 일부는 땅 위로 보임)
        const float height = RESIN_HALF_Z * 2.f * DEPOSIT_PIECE_BASE_SCALE * pc.sz;
        pc.P = p - pu * (height * resource_rand_float(0.f, PIECE_SINK_MAX));

        dep.m_pieces.push_back(pc);
    }

    if (dep.m_pieces.empty()) return false;
    g_deposits.push_back(dep);
    return true;
}

// 서버 시작 시 행성에 자원 무리를 배치한다. 서버 시작 때 한 번만 부를 것
// g_deposit_lock을 안에서 잡는다
void spawn_initial_resources()
{
    static constexpr unsigned char KINDS[] = { ITEM_RESIN, ITEM_COMPOUND, ITEM_ORGANIC };
    constexpr int KIND_COUNT = static_cast<int>(sizeof(KINDS) / sizeof(KINDS[0]));

    std::lock_guard<std::mutex> lock(g_deposit_lock);
    int fail_count = 0;                                     // 땅을 못 찾아서 못 놓은 자원 무리 수

    // 1) 시연용: 플레이어 시작 위치 근처, 레진/화합물/유기물 차례로
    const V3 spawn_dir = normalize(V3{ PLAYER_SPAWN_X, PLAYER_SPAWN_Y, PLAYER_SPAWN_Z });
    for (int i = 0; i < RESOURCE_DEMO_DEPOSIT_COUNT; ++i)
    {
        V3 d;
        jitter_direction(spawn_dir.x, spawn_dir.y, spawn_dir.z, RESOURCE_DEMO_SPREAD_CM, d.x, d.y, d.z);
        if (!build_deposit(d, KINDS[i % KIND_COUNT])) ++fail_count;
    }

    // 2) 행성 전체
    for (int i = 0; i < RESOURCE_DEPOSIT_COUNT; ++i)
    {
        V3 d;
        random_direction_on_sphere(d.x, d.y, d.z);
        if (!build_deposit(d, KINDS[resource_rand_int(0, KIND_COUNT - 1)])) ++fail_count;
    }

    // 결과 세기
    int count[ITEM_COUNT] = {};
    int pieces = 0;
    for (const DEPOSIT& dep : g_deposits)
    {
        ++count[dep.m_item];
        pieces += static_cast<int>(dep.m_pieces.size());
    }
    printf("[resource] 자원 무리 %zu개 (레진 %d, 화합물 %d, 유기물 %d), 자원 %d개, 실패 %d\n",
        g_deposits.size(), count[ITEM_RESIN], count[ITEM_COMPOUND], count[ITEM_ORGANIC], pieces, fail_count);
    fflush(stdout);
}