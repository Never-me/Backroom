#include <glad/glad.h>
#include <GLFW/glfw3.h>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <iostream>
#include <vector>
#include <string>
#include <fstream>
#include <sstream>
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <ctime>

#include "Shader.h"
#include "Camera.h"

// ===== 迷宫参数 =====
const int   GRID = 9;        // 9x9 网格
const float CELL = 5.0f;     // 每格边长
const float WALL_H = 3.2f;   // 层高
const float PLAYER_R = 0.45f;
const float EYE_HEIGHT = 1.6f;

// 格子坐标 <-> 世界坐标（世界原点对齐网格中心）
float cellWorld(int i) { return (i - (GRID - 1) / 2.0f) * CELL; }
int worldCell(float x) { return (int)std::round(x / CELL + (GRID - 1) / 2.0f); }

// ===== 迷宫数据 =====
// 每格四面墙: 0=北(-z) 1=东(+x) 2=南(+z) 3=西(-x)
static bool g_walls[GRID][GRID][4];
static float g_height[GRID][GRID];   // 每格中心高度（由角点平均得到）
static int   g_seed = 0;

// 高度层级：0=低平层，1=高平层；坡道格负责连接两层
const float LEVEL_H = 2.2f;
static int   g_level[GRID][GRID];
static int   g_ramp[GRID][GRID];     // 0=平地，1=向东升，2=向西升，3=向南升，4=向北升
static float g_corner[GRID + 1][GRID + 1]; // 全局顶点高度，保证相邻格无缝

// 墙体碰撞盒（轴对齐矩形，x/z 范围），用于圆-矩形平滑碰撞
struct WallBox { float minX, maxX, minZ, maxZ; };
static std::vector<WallBox> g_wallBoxes;

// 地毯拖痕：每段是真实开放走廊上的一条线段 (x1,z1)->(x2,z2)
struct DragTrail { glm::vec2 a, b; };
static std::vector<DragTrail> g_dragTrails;

// 全局相机
static Camera g_camera(glm::vec3(0.0f, EYE_HEIGHT, 0.0f));
static float g_lastMouseX = 500.0f, g_lastMouseY = 350.0f;
static bool  g_firstMouse = true;

// 体力系统
const float STAMINA_MAX = 100.0f;
const float STAMINA_DRAIN = 30.0f;
const float STAMINA_REGEN = 18.0f;
const float STAMINA_EXHAUSTED_LOCK = 20.0f;
const float RUN_SPEED_MULT = 1.85f;
static float g_stamina = STAMINA_MAX;
static bool  g_exhausted = false;
static bool  g_running = false;

// 动态人影：在玩家前方远处刷新，靠近时隐入黑暗
static glm::vec3 g_anomalyPos(0.0f);
static float g_anomalyAlpha = 0.0f;
static float g_anomalyLife = 0.0f;
static float g_anomalyCooldown = 0.0f;
static bool  g_anomalyActive = false;

// 窗口尺寸
static int g_winW = 1000, g_winH = 700;

// 某个格子在指定顶点处应给出的高度
static float proposedCornerHeight(int i, int j, int ci, int cj)
{
    if (g_ramp[i][j] == 0)
        return g_level[i][j] ? LEVEL_H : 0.0f;

    bool highSide = false;
    switch (g_ramp[i][j])
    {
    case 1: highSide = (ci == i + 1); break; // 向东升
    case 2: highSide = (ci == i);     break; // 向西升
    case 3: highSide = (cj == j + 1); break; // 向南升
    case 4: highSide = (cj == j);     break; // 向北升
    }
    return highSide ? LEVEL_H : 0.0f;
}

// 重建全局顶点高度和格子中心高度
static void rebuildHeightField()
{
    for (int ci = 0; ci <= GRID; ci++)
        for (int cj = 0; cj <= GRID; cj++)
        {
            float h = 0.0f;
            bool first = true;
            for (int di = -1; di <= 0; di++)
                for (int dj = -1; dj <= 0; dj++)
                {
                    int i = ci + di, j = cj + dj;
                    if (i < 0 || i >= GRID || j < 0 || j >= GRID) continue;
                    float ph = proposedCornerHeight(i, j, ci, cj);
                    if (first) { h = ph; first = false; }
                    else h = std::max(h, ph);
                }
            g_corner[ci][cj] = first ? 0.0f : h;
        }

    for (int i = 0; i < GRID; i++)
        for (int j = 0; j < GRID; j++)
            g_height[i][j] = (g_corner[i][j] + g_corner[i + 1][j]
                            + g_corner[i + 1][j + 1] + g_corner[i][j + 1]) * 0.25f;
}

// ===== 迷宫生成：随机 DFS + 额外打通多个分支 =====
void generateMaze(unsigned int seed)
{
    g_seed = (int)seed;
    std::srand(seed);
    for (int i = 0; i < GRID; i++)
        for (int j = 0; j < GRID; j++)
        {
            for (int d = 0; d < 4; d++) g_walls[i][j][d] = true;
            g_height[i][j] = 0.0f;
        }

    bool visited[GRID][GRID] = {false};
    int di[4] = {0, 1, 0, -1};
    int dj[4] = {-1, 0, 1, 0};
    int si = std::rand() % GRID, sj = std::rand() % GRID;
    std::vector<std::pair<int,int>> stack;
    stack.push_back({si, sj});
    visited[si][sj] = true;

    while (!stack.empty())
    {
        auto cur = stack.back();
        std::vector<int> opts;
        for (int d = 0; d < 4; d++)
        {
            int ni = cur.first + di[d], nj = cur.second + dj[d];
            if (ni >= 0 && ni < GRID && nj >= 0 && nj < GRID && !visited[ni][nj])
                opts.push_back(d);
        }
        if (opts.empty()) { stack.pop_back(); continue; }
        int d = opts[std::rand() % opts.size()];
        int ni = cur.first + di[d], nj = cur.second + dj[d];
        g_walls[cur.first][cur.second][d] = false;
        g_walls[ni][nj][(d + 2) % 4] = false;
        visited[ni][nj] = true;
        stack.push_back({ni, nj});
    }

    // 额外打通 12 堵内墙 → 多个可走通的分支/环路
    int opened = 0;
    while (opened < 12)
    {
        int i = 1 + std::rand() % (GRID - 2);
        int j = 1 + std::rand() % (GRID - 2);
        int d = std::rand() % 4;
        int ni = i + di[d], nj = j + dj[d];
        if (ni < 0 || ni >= GRID || nj < 0 || nj >= GRID) continue;
        if (!g_walls[i][j][d]) continue;
        g_walls[i][j][d] = false;
        g_walls[ni][nj][(d + 2) % 4] = false;
        opened++;
    }

    // 高度层级：从随机格子沿连通通路扩散出一块高台，其余为低平层
    bool high[GRID][GRID] = {false};
    int hi = std::rand() % GRID, hj = std::rand() % GRID;
    std::vector<std::pair<int,int>> q;
    q.push_back({hi, hj});
    high[hi][hj] = true;
    int highCount = 1;
    size_t head = 0;
    while (head < q.size() && highCount < 12)
    {
        auto cur = q[head++];
        for (int d = 0; d < 4 && highCount < 12; d++)
        {
            int ni = cur.first + di[d], nj = cur.second + dj[d];
            if (ni < 0 || ni >= GRID || nj < 0 || nj >= GRID) continue;
            if (high[ni][nj] || g_walls[cur.first][cur.second][d]) continue;
            high[ni][nj] = true;
            highCount++;
            q.push_back({ni, nj});
        }
    }

    for (int i = 0; i < GRID; i++)
        for (int j = 0; j < GRID; j++)
        {
            g_level[i][j] = high[i][j] ? 1 : 0;
            g_ramp[i][j] = 0;
        }

    // 在低层与高层的连通开口处挑 2~3 个作为真实坡道
    struct RampEdge { int i, j, d; };
    std::vector<RampEdge> cand;
    for (int i = 0; i < GRID; i++)
        for (int j = 0; j < GRID; j++)
        {
            if (high[i][j]) continue;
            for (int d = 0; d < 4; d++)
            {
                int ni = i + di[d], nj = j + dj[d];
                if (ni < 0 || ni >= GRID || nj < 0 || nj >= GRID) continue;
                if (high[ni][nj] && !g_walls[i][j][d])
                    cand.push_back({i, j, d});
            }
        }

    for (size_t t = cand.size(); t > 1; t--)
        std::swap(cand[t - 1], cand[std::rand() % t]);

    std::vector<bool> usedLow(GRID * GRID, false);
    int made = 0;
    for (const RampEdge& e : cand)
    {
        int key = e.i * GRID + e.j;
        if (usedLow[key]) continue;

        int code = (e.d == 1) ? 1 : (e.d == 3) ? 2 : (e.d == 2) ? 3 : 4;
        g_ramp[e.i][e.j] = code;
        usedLow[key] = true;
        made++;
        if (made >= 3) break;
    }

    rebuildHeightField();
}

// ===== 几何 =====
struct Vertex { float x, y, z, u, v, t; }; // type: 0地毯 1墙纸 2天花板 3灯板 5异常轮廓
static std::vector<Vertex> g_vertices;

void addQuad(Vertex a, Vertex b, Vertex c, Vertex d)
{
    g_vertices.push_back(a); g_vertices.push_back(b); g_vertices.push_back(c);
    g_vertices.push_back(a); g_vertices.push_back(c); g_vertices.push_back(d);
}

// 建一堵有厚度的墙（薄长方体）。A(ax,az)→B(bx,bz) 是墙中心线两端，
// ha/hb 是两端地面高度，nx/nz 是水平法线（单位向量）。
// 两个大面 + 两个端面（门洞截面）+ 顶面，从侧面看能看到厚度。
void addWallBox(float ax, float az, float bx, float bz, float ha, float hb, float nx, float nz)
{
    const float T = 0.14f;            // 墙厚
    const float ht = T * 0.5f;
    float wallLen = std::sqrt((bx-ax)*(bx-ax) + (bz-az)*(bz-az));
    float ta = ha + WALL_H, tb = hb + WALL_H;

    // 中心线两侧偏移后的四个底点
    float amx = ax-nx*ht, amz = az-nz*ht;   // A-
    float apx = ax+nx*ht, apz = az+nz*ht;   // A+
    float bmx = bx-nx*ht, bmz = bz-nz*ht;   // B-
    float bpx = bx+nx*ht, bpz = bz+nz*ht;   // B+

    // +n 大面
    addQuad({apx,ha,apz, 0,ha,1}, {bpx,hb,bpz, wallLen,hb,1},
            {bpx,tb,bpz, wallLen,tb,1}, {apx,ta,apz, 0,ta,1});
    // -n 大面
    addQuad({bmx,hb,bmz, 0,hb,1}, {amx,ha,amz, wallLen,ha,1},
            {amx,ta,amz, wallLen,ta,1}, {bmx,tb,bmz, 0,tb,1});
    // A 端面（门洞处露出的墙截面）
    addQuad({amx,ha,amz, 0,ha,1}, {apx,ha,apz, T,ha,1},
            {apx,ta,apz, T,ta,1}, {amx,ta,amz, 0,ta,1});
    // B 端面
    addQuad({bpx,hb,bpz, 0,hb,1}, {bmx,hb,bmz, T,hb,1},
            {bmx,tb,bmz, T,tb,1}, {bpx,tb,bpz, 0,tb,1});
    // 顶面
    addQuad({apx,ta,apz, 0,0,2}, {bpx,tb,bpz, wallLen,0,2},
            {bmx,tb,bmz, wallLen,T,2}, {amx,ta,amz, 0,T,2});
}

// 直接使用全局顶点高度；相邻格共享同一顶点，地板/天花板/墙不会因层级变化裂开
float cornerHeight(int ci, int cj)
{
    ci = std::max(0, std::min(GRID, ci));
    cj = std::max(0, std::min(GRID, cj));
    return g_corner[ci][cj];
}

// 选一个开口的格子作为相机起点，朝向第一个开口
void findStartPosition()
{
    for (int i = 0; i < GRID; i++)
        for (int j = 0; j < GRID; j++)
            if (!g_walls[i][j][0] || !g_walls[i][j][1] || !g_walls[i][j][2] || !g_walls[i][j][3])
            {
                g_camera = Camera(glm::vec3(cellWorld(i), g_height[i][j] + EYE_HEIGHT, cellWorld(j)));
                if (!g_walls[i][j][0])      g_camera.Yaw = -90.0f;
                else if (!g_walls[i][j][1]) g_camera.Yaw = 0.0f;
                else if (!g_walls[i][j][2]) g_camera.Yaw = 90.0f;
                else                        g_camera.Yaw = 180.0f;
                g_camera.ProcessMouseMovement(0, 0);
                return;
            }
}

void buildMaze()
{
    g_vertices.clear();
    g_wallBoxes.clear();
    const float HW = CELL / 2.0f;

    for (int i = 0; i < GRID; i++)
        for (int j = 0; j < GRID; j++)
        {
            float cx = cellWorld(i), cz = cellWorld(j);
            float x0 = cx - HW, x1 = cx + HW, z0 = cz - HW, z1 = cz + HW;

            // 四个角点高度（相邻格共享角点 → 地面/天花板连续，无缝隙）
            float hNW = cornerHeight(i, j);       // 西北角
            float hNE = cornerHeight(i + 1, j);   // 东北角
            float hSE = cornerHeight(i + 1, j + 1);
            float hSW = cornerHeight(i, j + 1);

            // 地板：坡道与平地使用同一种普通地毯材质
            addQuad({x0,hNW,z0, x0,z0,0}, {x1,hNE,z0, x1,z0,0},
                    {x1,hSE,z1, x1,z1,0}, {x0,hSW,z1, x0,z1,0});
            // 天花板（同样四角平滑）
            addQuad({x0,hNW+WALL_H,z0, x0,z0,2}, {x1,hNE+WALL_H,z0, x1,z0,2},
                    {x1,hSE+WALL_H,z1, x1,z1,2}, {x0,hSW+WALL_H,z1, x0,z1,2});

            // 有厚度的墙。相邻格共享一堵墙，只建一次避免重叠：
            // 北墙、西墙总是建；南墙只在外圈(j==GRID-1)建；东墙只在外圈(i==GRID-1)建。
            // 同时登记碰撞盒（墙厚的 xz 范围，半厚 0.07）
            const float HT = 0.07f;
            if (g_walls[i][j][0])
            { addWallBox(x0,z0, x1,z0, hNW,hNE, 0,-1); g_wallBoxes.push_back({x0,x1,z0-HT,z0+HT}); } // 北
            if (g_walls[i][j][3])
            { addWallBox(x0,z1, x0,z0, hSW,hNW, -1,0); g_wallBoxes.push_back({x0-HT,x0+HT,z0,z1}); } // 西
            if (j == GRID-1 && g_walls[i][j][2])
            { addWallBox(x1,z1, x0,z1, hSE,hSW, 0,1); g_wallBoxes.push_back({x0,x1,z1-HT,z1+HT}); } // 南（外圈）
            if (i == GRID-1 && g_walls[i][j][1])
            { addWallBox(x1,z0, x1,z1, hNE,hSE, 1,0); g_wallBoxes.push_back({x1-HT,x1+HT,z0,z1}); } // 东（外圈）

            // 灯板只放在完全平坦的天花板上，避免与斜面相交
            float hmax4 = std::max(std::max(hNW, hNE), std::max(hSE, hSW));
            float hmin4 = std::min(std::min(hNW, hNE), std::min(hSE, hSW));
            bool nearRamp = (i > 0 && g_ramp[i - 1][j]) || (i < GRID - 1 && g_ramp[i + 1][j]) ||
                            (j > 0 && g_ramp[i][j - 1]) || (j < GRID - 1 && g_ramp[i][j + 1]);
            if ((i + j) % 3 == 0 && hmax4 - hmin4 < 0.01f && !nearRamp)
            {
                float ly = (hNW + hNE + hSE + hSW) / 4.0f + WALL_H - 0.03f;
                float hw = 1.3f, hd = 0.35f;
                addQuad({cx-hw,ly,cz-hd, 0,0,3}, {cx+hw,ly,cz-hd, 1,0,3},
                        {cx+hw,ly,cz+hd, 1,1,3}, {cx-hw,ly,cz+hd, 0,1,3});
            }
        }

    // 人影已停用；替换为程序化地毯拖痕，拖痕不生成额外几何。
}

// ===== 地毯拖痕：从真实开放走廊中挑几条，交给着色器生成磨损带 =====
static void generateDragTrails()
{
    g_dragTrails.clear();

    // 从每条开放走廊的起点出发，沿真实通道延伸最多 3 格，
    // 让拖痕是"被拖过一段距离"，而不是孤立的一小块污渍。
    std::vector<DragTrail> cand;
    for (int i = 0; i < GRID; i++)
        for (int j = 0; j < GRID; j++)
        {
            // 横向 (+i)：仅当左侧不通时作为起点，避免同一走廊重复候选
            if (i < GRID - 1 && !g_walls[i][j][1] &&
                (i == 0 || g_walls[i - 1][j][1]))
            {
                int ei = i;
                while (ei < GRID - 1 && !g_walls[ei][j][1] && (ei - i) < 3) ei++;
                cand.push_back({glm::vec2(cellWorld(i), cellWorld(j)),
                                glm::vec2(cellWorld(ei), cellWorld(j))});
            }
            // 纵向 (+j)
            if (j < GRID - 1 && !g_walls[i][j][2] &&
                (j == 0 || g_walls[i][j - 1][2]))
            {
                int ej = j;
                while (ej < GRID - 1 && !g_walls[i][ej][2] && (ej - j) < 3) ej++;
                cand.push_back({glm::vec2(cellWorld(i), cellWorld(j)),
                                glm::vec2(cellWorld(i), cellWorld(ej))});
            }
        }

    for (size_t t = cand.size(); t > 1; t--)
        std::swap(cand[t - 1], cand[std::rand() % t]);

    for (const DragTrail& raw : cand)
    {
        glm::vec2 mid = (raw.a + raw.b) * 0.5f;
        bool tooClose = false;
        for (const DragTrail& exist : g_dragTrails)
        {
            glm::vec2 em = (exist.a + exist.b) * 0.5f;
            if (glm::distance(mid, em) < CELL * 1.2f) { tooClose = true; break; }
        }
        if (tooClose) continue;

        glm::vec2 dir = glm::normalize(raw.b - raw.a);
        glm::vec2 perp = glm::vec2(-dir.y, dir.x);
        float off = ((std::rand() % 2) ? 1.0f : -1.0f) * (0.25f + (float)(std::rand() % 3) * 0.12f);
        DragTrail tr = {raw.a + perp * off, raw.b + perp * off};
        g_dragTrails.push_back(tr);
        if (g_dragTrails.size() >= 6) break;
    }
}

// ===== 动态人影函数保留但已停用 =====
static float groundHeightAt(float x, float z)
{
    int i = std::max(0, std::min(GRID - 1, worldCell(x)));
    int j = std::max(0, std::min(GRID - 1, worldCell(z)));
    float HW = CELL / 2.0f;
    float cx = cellWorld(i), cz = cellWorld(j);
    float tx = std::max(0.0f, std::min(1.0f, (x - (cx - HW)) / CELL));
    float tz = std::max(0.0f, std::min(1.0f, (z - (cz - HW)) / CELL));
    float hNW = cornerHeight(i, j), hNE = cornerHeight(i + 1, j);
    float hSE = cornerHeight(i + 1, j + 1), hSW = cornerHeight(i, j + 1);
    return hNW * (1-tx) * (1-tz) + hNE * tx * (1-tz)
         + hSE * tx * tz + hSW * (1-tx) * tz;
}

static bool shadowSpotFree(float x, float z)
{
    float limit = (GRID / 2.0f) * CELL - 1.0f;
    if (std::abs(x) > limit || std::abs(z) > limit) return false;

    // 人影可以站在平地上，也可以站在坡道上；只要不在墙体里即可。
    for (const WallBox& b : g_wallBoxes)
        if (x > b.minX - 0.7f && x < b.maxX + 0.7f &&
            z > b.minZ - 0.7f && z < b.maxZ + 0.7f)
            return false;

    return true;
}

static bool hasLineOfSight(float ax, float az, float bx, float bz)
{
    float dx = bx - ax, dz = bz - az;
    float dist = std::sqrt(dx * dx + dz * dz);
    int steps = std::max(2, (int)(dist / 0.25f));

    for (int s = 1; s < steps; s++)
    {
        float t = (float)s / (float)steps;
        float x = ax + dx * t;
        float z = az + dz * t;
        for (const WallBox& b : g_wallBoxes)
            if (x > b.minX - 0.04f && x < b.maxX + 0.04f &&
                z > b.minZ - 0.04f && z < b.maxZ + 0.04f)
                return false;
    }
    return true;
}

static void spawnAnomalyAhead()
{
    float yaw = glm::radians(g_camera.Yaw);
    float offsets[9] = {0.0f, 8.0f, -8.0f, 16.0f, -16.0f,
                        24.0f, -24.0f, 32.0f, -32.0f};
    float dists[6] = {12.0f, 11.0f, 10.0f, 9.0f, 8.0f, 7.0f};

    for (float dist : dists)
        for (float off : offsets)
        {
            float a = yaw + glm::radians(off);
            float x = g_camera.Position.x + std::cos(a) * dist;
            float z = g_camera.Position.z + std::sin(a) * dist;
            if (!shadowSpotFree(x, z)) continue;
            if (!hasLineOfSight(g_camera.Position.x, g_camera.Position.z, x, z)) continue;

            g_anomalyPos = glm::vec3(x, groundHeightAt(x, z) + 0.02f, z);
            g_anomalyActive = true;
            g_anomalyLife = 0.0f;
            g_anomalyAlpha = 0.0f;
            return;
        }

    g_anomalyActive = false;
    g_anomalyAlpha = 0.0f;
    g_anomalyCooldown = 0.5f;
}

static void updateAnomaly(float deltaTime, float forcedLife = -1.0f)
{
    const float FADE_IN = 0.6f;
    const float HOLD = 2.2f;
    const float FADE_OUT = 0.6f;
    const float LIFE = FADE_IN + HOLD + FADE_OUT;
    const float COOLDOWN = 2.0f;

    if (!g_anomalyActive)
    {
        g_anomalyCooldown -= deltaTime;
        if (g_anomalyCooldown <= 0.0f)
            spawnAnomalyAhead();
        if (!g_anomalyActive) return;
    }

    if (forcedLife >= 0.0f)
        g_anomalyLife = std::max(0.0f, std::min(LIFE - 0.01f, forcedLife));
    else
        g_anomalyLife += deltaTime;

    if (g_anomalyLife < FADE_IN)
        g_anomalyAlpha = g_anomalyLife / FADE_IN;
    else if (g_anomalyLife < FADE_IN + HOLD)
        g_anomalyAlpha = 1.0f;
    else
        g_anomalyAlpha = 1.0f - (g_anomalyLife - FADE_IN - HOLD) / FADE_OUT;

    float dx = g_anomalyPos.x - g_camera.Position.x;
    float dz = g_anomalyPos.z - g_camera.Position.z;
    float dist = std::sqrt(dx * dx + dz * dz);
    float t = std::max(0.0f, std::min(1.0f, (dist - 4.0f) / 5.0f));
    float proximity = t * t * (3.0f - 2.0f * t);
    g_anomalyAlpha *= proximity;

    if (g_anomalyAlpha < 0.01f)
    {
        g_anomalyActive = false;
        g_anomalyAlpha = 0.0f;
        g_anomalyCooldown = COOLDOWN + (float)(std::rand() % 100) / 100.0f;
    }
}

// ===== 碰撞：圆 vs 墙盒的平滑推出（墙角/端面不瞬移）+ 地面高度跟随 =====
void resolveCollision()
{
    glm::vec3& p = g_camera.Position;

    // 世界边界
    float limit = (GRID / 2.0f) * CELL - PLAYER_R;
    p.x = std::max(-limit, std::min(limit, p.x));
    p.z = std::max(-limit, std::min(limit, p.z));

    // 圆-矩形碰撞：迭代几次让墙角处多墙同时接触时也能收敛
    for (int iter = 0; iter < 4; iter++)
    {
        bool moved = false;
        for (const WallBox& b : g_wallBoxes)
        {
            // 圆心到矩形的最近点
            float nx = std::max(b.minX, std::min(p.x, b.maxX));
            float nz = std::max(b.minZ, std::min(p.z, b.maxZ));
            float dx = p.x - nx;
            float dz = p.z - nz;
            float dist2 = dx * dx + dz * dz;
            if (dist2 >= PLAYER_R * PLAYER_R) continue;  // 未接触

            if (dist2 > 1e-8f)
            {
                // 正常情况：沿最近点法线推出，滑动自然
                float dist = std::sqrt(dist2);
                float push = PLAYER_R - dist;
                p.x += (dx / dist) * push;
                p.z += (dz / dist) * push;
            }
            else
            {
                // 圆心正好落在墙内（极端情况）：沿最浅的一侧推出
                float dLeft = p.x - b.minX, dRight = b.maxX - p.x;
                float dBack = p.z - b.minZ, dFront = b.maxZ - p.z;
                float m = std::min(std::min(dLeft, dRight), std::min(dBack, dFront));
                if (m == dLeft)       p.x = b.minX - PLAYER_R;
                else if (m == dRight) p.x = b.maxX + PLAYER_R;
                else if (m == dBack)  p.z = b.minZ - PLAYER_R;
                else                  p.z = b.maxZ + PLAYER_R;
            }
            moved = true;
        }
        if (!moved) break;
    }

    // 地面高度双线性插值（与地板网格一致），上坡/下坡平滑跟随
    int i = std::max(0, std::min(GRID - 1, worldCell(p.x)));
    int j = std::max(0, std::min(GRID - 1, worldCell(p.z)));
    float HW = CELL / 2.0f;
    float cx = cellWorld(i), cz = cellWorld(j);
    float tx = std::max(0.0f, std::min(1.0f, (p.x - (cx - HW)) / CELL));
    float tz = std::max(0.0f, std::min(1.0f, (p.z - (cz - HW)) / CELL));
    float hNW = cornerHeight(i, j), hNE = cornerHeight(i + 1, j);
    float hSE = cornerHeight(i + 1, j + 1), hSW = cornerHeight(i, j + 1);
    float h = hNW * (1-tx) * (1-tz) + hNE * tx * (1-tz)
            + hSE * tx * tz + hSW * (1-tx) * tz;
    p.y = h + EYE_HEIGHT;
}

bool updateStamina(GLFWwindow* window, float deltaTime)
{
    bool shiftDown = (glfwGetKey(window, GLFW_KEY_LEFT_SHIFT) == GLFW_PRESS) ||
                     (glfwGetKey(window, GLFW_KEY_RIGHT_SHIFT) == GLFW_PRESS);
    bool moving = (glfwGetKey(window, GLFW_KEY_W) == GLFW_PRESS) ||
                  (glfwGetKey(window, GLFW_KEY_S) == GLFW_PRESS) ||
                  (glfwGetKey(window, GLFW_KEY_A) == GLFW_PRESS) ||
                  (glfwGetKey(window, GLFW_KEY_D) == GLFW_PRESS);

    if (g_exhausted && g_stamina >= STAMINA_EXHAUSTED_LOCK) g_exhausted = false;
    bool wantRun = shiftDown && moving && !g_exhausted && g_stamina > 0.0f;
    if (wantRun)
    {
        g_stamina -= STAMINA_DRAIN * deltaTime;
        if (g_stamina <= 0.0f) { g_stamina = 0.0f; g_exhausted = true; wantRun = false; }
    }
    else
    {
        g_stamina += STAMINA_REGEN * deltaTime;
        if (g_stamina > STAMINA_MAX) g_stamina = STAMINA_MAX;
    }
    g_running = wantRun;
    return wantRun;
}

void processInput(GLFWwindow* window, float deltaTime, bool running)
{
    if (glfwGetKey(window, GLFW_KEY_ESCAPE) == GLFW_PRESS)
        glfwSetWindowShouldClose(window, true);
    float baseSpeed = 3.0f;
    g_camera.MovementSpeed = baseSpeed * (running ? RUN_SPEED_MULT : 1.0f);
    if (glfwGetKey(window, GLFW_KEY_W) == GLFW_PRESS) { g_camera.ProcessKeyboard(FORWARD, deltaTime);  resolveCollision(); }
    if (glfwGetKey(window, GLFW_KEY_S) == GLFW_PRESS) { g_camera.ProcessKeyboard(BACKWARD, deltaTime); resolveCollision(); }
    if (glfwGetKey(window, GLFW_KEY_A) == GLFW_PRESS) { g_camera.ProcessKeyboard(LEFT, deltaTime);     resolveCollision(); }
    if (glfwGetKey(window, GLFW_KEY_D) == GLFW_PRESS) { g_camera.ProcessKeyboard(RIGHT, deltaTime);    resolveCollision(); }
}

void framebuffer_size_callback(GLFWwindow* window, int width, int height)
{
    glViewport(0, 0, width, height);
    g_winW = width; g_winH = height;
}

void mouse_callback(GLFWwindow* window, double xpos, double ypos)
{
    if (g_firstMouse) { g_lastMouseX = (float)xpos; g_lastMouseY = (float)ypos; g_firstMouse = false; }
    float xoffset = (float)xpos - g_lastMouseX;
    float yoffset = g_lastMouseY - (float)ypos;
    g_lastMouseX = (float)xpos; g_lastMouseY = (float)ypos;
    g_camera.ProcessMouseMovement(xoffset, yoffset);
}

// 帧缓冲截图
void saveScreenshot(const char* path, int w, int h)
{
    std::vector<unsigned char> pixels(w * h * 4);
    glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
    int rowSize = ((w * 3 + 3) / 4) * 4;
    std::vector<unsigned char> img(rowSize * h, 0);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++)
        {
            int src = (y * w + x) * 4;
            int dst = y * rowSize + x * 3;
            img[dst+0] = pixels[src+2]; img[dst+1] = pixels[src+1]; img[dst+2] = pixels[src+0];
        }
    unsigned int dataSize = rowSize * h;
    unsigned char header[54] = {0};
    header[0]='B'; header[1]='M';
    auto put32=[&](int o,unsigned int v){header[o]=v&0xFF;header[o+1]=(v>>8)&0xFF;header[o+2]=(v>>16)&0xFF;header[o+3]=(v>>24)&0xFF;};
    auto put16=[&](int o,unsigned short v){header[o]=v&0xFF;header[o+1]=(v>>8)&0xFF;};
    put32(2,54+dataSize); put32(10,54); put32(14,40); put32(18,w); put32(22,h);
    put16(26,1); put16(28,24); put32(34,dataSize);
    std::ofstream f(path,std::ios::binary);
    f.write((char*)header,54); f.write((char*)img.data(),img.size());
    std::cout << "Screenshot saved: " << path << std::endl;
}

// ===== HUD 通用绘制：矩形 / 旋转矩形 / 线段 / 圆形裁剪 =====
static void setHudClipCircle(Shader& shader, bool enabled,
                             float cx, float cy, float radius)
{
    shader.setInt("uClipMode", enabled ? 1 : 0);
    shader.setVec4("uClipCircle", cx, cy, radius, 0.0f);
}

// 以中心点绘制可旋转矩形
static void drawHudRectRot(Shader& shader, unsigned int hudVAO,
                           float cx, float cy, float w, float h,
                           float angle, const glm::vec3& color)
{
    if (w <= 0.0f || h <= 0.0f) return;
    shader.setVec4("uRect", cx, cy, w, h);
    shader.setFloat("uAngle", angle);
    shader.setVec3("uColor", color);
    shader.setFloat("uBorder", 0.0f);
    glBindVertexArray(hudVAO);
    glDrawArrays(GL_TRIANGLES, 0, 6);
}

// 兼容旧调用：x/y 是左下角
static void drawHudRect(Shader& shader, unsigned int hudVAO,
                        float x, float y, float w, float h,
                        const glm::vec3& color)
{
    drawHudRectRot(shader, hudVAO, x + w * 0.5f, y + h * 0.5f,
                   w, h, 0.0f, color);
}

// 绘制任意方向线段（用于旋转后的墙）
static void drawHudSegment(Shader& shader, unsigned int hudVAO,
                           float x1, float y1, float x2, float y2,
                           float thickness, const glm::vec3& color)
{
    float dx = x2 - x1, dy = y2 - y1;
    float len = std::sqrt(dx * dx + dy * dy);
    if (len <= 0.001f) return;

    float angle = std::atan2(dy, dx);
    drawHudRectRot(shader, hudVAO,
                   (x1 + x2) * 0.5f, (y1 + y2) * 0.5f,
                   len + thickness, thickness, angle, color);
}

// ===== 右上角圆形小地图：玩家居中，朝向永远朝上，地图随视角旋转 =====
void drawMinimap(Shader& hudShader, unsigned int hudVAO,
                 const glm::mat4& hudProjection, int winW, int winH)
{
    const float diameter = std::min({220.0f, winW * 0.35f, winH * 0.35f});
    const float margin   = std::min(18.0f, diameter * 0.08f);
    const float radius   = diameter * 0.5f;

    const float cx = (float)winW - margin - radius;
    const float cy = (float)winH - margin - radius;

    hudShader.use();
    hudShader.setMat4("uProjection", hudProjection);

    // 圆形外圈
    const float rim = std::max(4.0f, radius * 0.045f);
    setHudClipCircle(hudShader, true, cx, cy, radius + rim);
    drawHudRect(hudShader, hudVAO,
                cx - radius - rim, cy - radius - rim,
                (radius + rim) * 2.0f, (radius + rim) * 2.0f,
                glm::vec3(0.045f, 0.040f, 0.030f));

    // 圆形底板
    setHudClipCircle(hudShader, true, cx, cy, radius);
    drawHudRect(hudShader, hudVAO,
                cx - radius, cy - radius, diameter, diameter,
                glm::vec3(0.20f, 0.17f, 0.12f));

    // 整张迷宫按实际 g_walls 画进圆形，再整体随视角旋转。
    // 迷宫中心就是世界原点，外接圆半径用于保证旋转后四角仍在圆内。
    const float halfMaze = (GRID * CELL) * 0.5f;
    const float mazeCorner = halfMaze * 1.41421356f;
    const float scale = (radius * 0.92f) / mazeCorner;
    const float yaw = glm::radians(g_camera.Yaw);
    const float c = std::cos(yaw);
    const float s = std::sin(yaw);

    auto worldToMap = [&](float wx, float wz, float& sx, float& sy)
    {
        // 相对迷宫中心，而不是相对玩家；这样画出来的是完整实际布局
        float rx = -wx * s + wz * c;
        float ry =  wx * c + wz * s;

        sx = cx + rx * scale;
        sy = cy + ry * scale;
    };

    const float HW = CELL / 2.0f;
    const float lineW = std::max(2.0f, diameter * 0.011f);
    const glm::vec3 wallColor(0.93f, 0.80f, 0.45f);

    auto drawWorldWall = [&](float ax, float az, float bx, float bz)
    {
        float x1, y1, x2, y2;
        worldToMap(ax, az, x1, y1);
        worldToMap(bx, bz, x2, y2);
        drawHudSegment(hudShader, hudVAO, x1, y1, x2, y2, lineW, wallColor);
    };

    // 迷宫墙线：北/西全部画，南/东只画外圈，避免重复
    for (int i = 0; i < GRID; i++)
        for (int j = 0; j < GRID; j++)
        {
            float wx = cellWorld(i), wz = cellWorld(j);
            float x0 = wx - HW, x1 = wx + HW;
            float z0 = wz - HW, z1 = wz + HW;

            if (g_walls[i][j][0]) drawWorldWall(x0, z0, x1, z0); // 北
            if (g_walls[i][j][3]) drawWorldWall(x0, z0, x0, z1); // 西
            if (j == GRID - 1 && g_walls[i][j][2]) drawWorldWall(x0, z1, x1, z1); // 南外圈
            if (i == GRID - 1 && g_walls[i][j][1]) drawWorldWall(x1, z0, x1, z1); // 东外圈
        }

    // 玩家点按真实世界位置落在地图上，不再固定在圆心；方向由地图旋转体现
    const glm::vec3 playerColor(0.25f, 0.95f, 0.85f);
    float px, py;
    worldToMap(g_camera.Position.x, g_camera.Position.z, px, py);
    const float dotRadius = std::max(3.5f, radius * 0.028f);
    setHudClipCircle(hudShader, true, px, py, dotRadius);
    drawHudRectRot(hudShader, hudVAO,
                   px, py, dotRadius * 2.0f, dotRadius * 2.0f,
                   0.0f, playerColor);

    // 恢复裁剪，避免影响后续 HUD
    setHudClipCircle(hudShader, false, px, py, dotRadius);
}

int main(int argc, char** argv)
{
    bool shotMode = false;
    bool infoMode = false;
    unsigned int seed = (unsigned int)std::time(NULL);
    bool hasForcedYaw = false;
    float forcedYaw = 0.0f;
    bool hasForcedCell = false;
    int forcedI = 0, forcedJ = 0;
    bool hasForcedTime = false;
    float forcedTime = 0.0f;
    for (int a = 1; a < argc; a++)
    {
        std::string s = argv[a];
        if (s == "--info") infoMode = true;
        else if (s == "--shot") shotMode = true;
        else if (s.rfind("--shot=", 0) == 0) shotMode = true;
        else if (s.rfind("--seed=", 0) == 0) seed = (unsigned int)std::atoi(s.substr(7).c_str());
        else if (s.rfind("--at=", 0) == 0)
        {
            char comma;
            std::stringstream ss(s.substr(5));
            ss >> forcedI >> comma >> forcedJ;
            hasForcedCell = true;
        }
        else if (s.rfind("--yaw=", 0) == 0)
        {
            forcedYaw = (float)std::atof(s.substr(6).c_str());
            hasForcedYaw = true;
        }
        else if (s.rfind("--time=", 0) == 0)
        {
            forcedTime = (float)std::atof(s.substr(7).c_str());
            hasForcedTime = true;
        }
    }

    generateMaze(seed);
    buildMaze();
    generateDragTrails();
    findStartPosition();
    if (hasForcedCell)
    {
        forcedI = std::max(0, std::min(GRID - 1, forcedI));
        forcedJ = std::max(0, std::min(GRID - 1, forcedJ));
        g_camera.Position = glm::vec3(cellWorld(forcedI),
                                      g_height[forcedI][forcedJ] + EYE_HEIGHT,
                                      cellWorld(forcedJ));
    }
    if (hasForcedYaw)
    {
        g_camera.Yaw = forcedYaw;
        g_camera.ProcessMouseMovement(0, 0);
    }
    std::cout << "Maze seed: " << g_seed << std::endl;
    if (infoMode)
    {
        std::cout << "START=" << worldCell(g_camera.Position.x) << ","
                  << worldCell(g_camera.Position.z) << std::endl;
        for (int i = 0; i < GRID; i++)
        {
            for (int j = 0; j < GRID; j++)
            {
                char ch = '.';
                if (g_ramp[i][j] == 1) ch = '>';
                else if (g_ramp[i][j] == 2) ch = '<';
                else if (g_ramp[i][j] == 3) ch = 'v';
                else if (g_ramp[i][j] == 4) ch = '^';
                else if (g_level[i][j]) ch = '#';
                std::cout << ch;
            }
            std::cout << std::endl;
        }
        std::cout << "DRAG=" << g_dragTrails.size();
        for (const DragTrail& tr : g_dragTrails)
            std::cout << " [" << tr.a.x << "," << tr.a.y << "->"
                      << tr.b.x << "," << tr.b.y << "]";
        std::cout << std::endl;
        return 0;
    }

    // 碰撞自测：不渲染，连续朝视角方向前进，输出每步位移，检测瞬移
    bool walkTest = false;
    for (int a = 1; a < argc; a++) if (std::string(argv[a]) == "--walktest") walkTest = true;
    if (walkTest)
    {
        // 斜向测试：从多个起始朝向沿对角线冲向墙角，检测最大单帧位移
        std::cout << "WALLBOXES=" << g_wallBoxes.size() << std::endl;
        float dt = 1.0f / 60.0f;
        float globalMax = 0.0f;
        for (int a = 0; a < argc; a++) {}
        // 测试多个角度：0/45/90/135/180/225/270/315 度
        float yaws[8] = {0, 45, 90, 135, 180, 225, 270, 315};
        for (int k = 0; k < 8; k++)
        {
            findStartPosition();
            g_camera.Yaw = yaws[k];
            g_camera.ProcessMouseMovement(0, 0);
            g_camera.MovementSpeed = 3.0f;
            float maxStep = 0.0f;
            glm::vec3 prev = g_camera.Position;
            for (int step = 0; step < 400; step++)
            {
                g_camera.ProcessKeyboard(FORWARD, dt);
                resolveCollision();
                glm::vec3 now = g_camera.Position;
                float stepDist = std::sqrt((now.x-prev.x)*(now.x-prev.x) + (now.z-prev.z)*(now.z-prev.z));
                maxStep = std::max(maxStep, stepDist);
                prev = now;
            }
            globalMax = std::max(globalMax, maxStep);
            std::cout << "yaw=" << yaws[k] << " MAX_STEP=" << maxStep << std::endl;
        }
        std::cout << "GLOBAL_MAX_STEP=" << globalMax << " (expected <= 0.051, no teleport)" << std::endl;
        return 0;
    }

    glfwInit();
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 3);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);

    GLFWwindow* window = glfwCreateWindow(1000, 700, "Backroom | Maze", NULL, NULL);
    if (window == NULL) { std::cout << "Failed to create GLFW window" << std::endl; glfwTerminate(); return -1; }
    glfwMakeContextCurrent(window);
    glfwSetFramebufferSizeCallback(window, framebuffer_size_callback);
    glfwSetCursorPosCallback(window, mouse_callback);
    if (!shotMode) glfwSetInputMode(window, GLFW_CURSOR, GLFW_CURSOR_DISABLED);

    if (!gladLoadGLLoader((GLADloadproc)glfwGetProcAddress))
    { std::cout << "Failed to initialize GLAD" << std::endl; return -1; }

    glEnable(GL_DEPTH_TEST);

    Shader ourShader("shaders/basic.vert", "shaders/basic.frag");
    Shader hudShader("shaders/hud.vert", "shaders/hud.frag");

    // HUD 单位四边形
    unsigned int hudVAO, hudVBO;
    glGenVertexArrays(1, &hudVAO); glGenBuffers(1, &hudVBO);
    glBindVertexArray(hudVAO); glBindBuffer(GL_ARRAY_BUFFER, hudVBO);
    float quad[] = {0,0, 1,0, 1,1, 0,0, 1,1, 0,1};
    glBufferData(GL_ARRAY_BUFFER, sizeof(quad), quad, GL_STATIC_DRAW);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 2*sizeof(float), (void*)0);
    glEnableVertexAttribArray(0);

    // 场景 VAO/VBO
    unsigned int VAO, VBO;
    glGenVertexArrays(1, &VAO); glGenBuffers(1, &VBO);
    glBindVertexArray(VAO); glBindBuffer(GL_ARRAY_BUFFER, VBO);
    glBufferData(GL_ARRAY_BUFFER, g_vertices.size()*sizeof(Vertex), g_vertices.data(), GL_STATIC_DRAW);
    glVertexAttribPointer(0,3,GL_FLOAT,GL_FALSE,6*sizeof(float),(void*)0); glEnableVertexAttribArray(0);
    glVertexAttribPointer(1,2,GL_FLOAT,GL_FALSE,6*sizeof(float),(void*)(3*sizeof(float))); glEnableVertexAttribArray(1);
    glVertexAttribPointer(2,1,GL_FLOAT,GL_FALSE,6*sizeof(float),(void*)(5*sizeof(float))); glEnableVertexAttribArray(2);

    // 灯位置：从灯板格子里取最多 9 个
    std::vector<glm::vec3> lights;
    for (int i = 0; i < GRID && lights.size() < 9; i++)
        for (int j = 0; j < GRID && lights.size() < 9; j++)
        {
            float h0 = cornerHeight(i, j), h1 = cornerHeight(i + 1, j);
            float h2 = cornerHeight(i + 1, j + 1), h3 = cornerHeight(i, j + 1);
            float hmaxL = std::max(std::max(h0, h1), std::max(h2, h3));
            float hminL = std::min(std::min(h0, h1), std::min(h2, h3));
            bool nearRampL = (i > 0 && g_ramp[i - 1][j]) || (i < GRID - 1 && g_ramp[i + 1][j]) ||
                             (j > 0 && g_ramp[i][j - 1]) || (j < GRID - 1 && g_ramp[i][j + 1]);
            if ((i + j) % 3 == 0 && hmaxL - hminL < 0.01f && !nearRampL)
                lights.push_back(glm::vec3(cellWorld(i), g_height[i][j] + WALL_H - 0.3f, cellWorld(j)));
        }
    glm::vec3 lightArr[9];
    for (int k = 0; k < 9; k++) lightArr[k] = (k < (int)lights.size()) ? lights[k] : glm::vec3(0.0f);

    int frameCount = 0;
    double fpsTimer = glfwGetTime();
    double lastFrame = glfwGetTime();

    while (!glfwWindowShouldClose(window))
    {
        double currentFrame = glfwGetTime();
        float deltaTime = (float)(currentFrame - lastFrame);
        lastFrame = currentFrame;
        // 限制最大步长（切窗口/掉帧时防止一步跨过墙）
        if (deltaTime > 0.05f) deltaTime = 0.05f;

        bool running = shotMode ? false : updateStamina(window, deltaTime);
        if (!shotMode) processInput(window, deltaTime, running);

        glm::mat4 projection = glm::perspective(glm::radians(70.0f), (float)g_winW/g_winH, 0.1f, 150.0f);
        glm::mat4 hudProjection = glm::ortho(0.0f,(float)g_winW,0.0f,(float)g_winH,-1.0f,1.0f);

        ourShader.use();
        float shaderTime = hasForcedTime ? forcedTime : (float)currentFrame;
        ourShader.setFloat("uTime", shaderTime);
        ourShader.setMat4("view", g_camera.GetViewMatrix());
        ourShader.setMat4("projection", projection);
        ourShader.setVec3("uCameraPos", g_camera.Position);
        ourShader.setVec2("uResolution", (float)g_winW, (float)g_winH);
        // 黑影已停用，保持 alpha=0
        ourShader.setFloat("uAnomalyAlpha", 0.0f);
        ourShader.setInt("uDragCount", (int)g_dragTrails.size());
        for (int k = 0; k < 6; k++)
        {
            std::string name = "uDragTrail[" + std::to_string(k) + "]";
            if (k < (int)g_dragTrails.size())
                ourShader.setVec4(name, glm::vec4(g_dragTrails[k].a.x, g_dragTrails[k].a.y,
                                                  g_dragTrails[k].b.x, g_dragTrails[k].b.y));
            else
                ourShader.setVec4(name, glm::vec4(0.0f));
        }
        glUniform3fv(glGetUniformLocation(ourShader.ID,"uLightPos"), 9, glm::value_ptr(lightArr[0]));
        ourShader.setInt("uLightCount", (int)lights.size());

        glClearColor(0.10f, 0.085f, 0.055f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        glBindVertexArray(VAO);
        glDrawArrays(GL_TRIANGLES, 0, (GLsizei)g_vertices.size());

        // 体力条 HUD
        glDisable(GL_DEPTH_TEST);
        hudShader.use();
        hudShader.setMat4("uProjection", hudProjection);
        setHudClipCircle(hudShader, false, 0.0f, 0.0f, 1.0f);
        float bx=40, by=40, bw=320, bh=18;
        float ratio = g_stamina / STAMINA_MAX;
        drawHudRect(hudShader, hudVAO,
                    bx-3, by-3, bw+6, bh+6,
                    glm::vec3(0.12f,0.10f,0.07f));
        float r = glm::clamp((1.0f-ratio)*2.0f,0.0f,1.0f);
        float g = glm::clamp(ratio*2.0f,0.0f,1.0f);
        glm::vec3 fillColor = glm::vec3(r*0.95f+0.15f, g*0.85f+0.15f, 0.15f);
        if (g_exhausted) fillColor = glm::vec3(0.85f,0.20f,0.15f);
        drawHudRect(hudShader, hudVAO,
                    bx, by, bw*ratio, bh, fillColor);

        // 右上角小地图
        drawMinimap(hudShader, hudVAO, hudProjection, g_winW, g_winH);

        glEnable(GL_DEPTH_TEST);

        frameCount++;
        if (currentFrame - fpsTimer >= 0.5)
        {
            int fps = (int)(frameCount / (currentFrame - fpsTimer));
            frameCount = 0; fpsTimer = currentFrame;
            std::stringstream ss;
            ss << "Backroom | FPS: " << fps
               << " | Pos: " << g_camera.Position.x << ", " << g_camera.Position.y << ", " << g_camera.Position.z
               << " | Seed: " << g_seed
               << (g_exhausted ? " (EXHAUSTED)" : (running ? " (RUNNING)" : ""))
               << (g_anomalyActive && g_anomalyAlpha > 0.15f ? " (SHADOW)" : "");
            glfwSetWindowTitle(window, ss.str().c_str());
        }

        if (shotMode) { saveScreenshot("shot.bmp", 1000, 700); break; }

        glfwSwapBuffers(window);
        glfwPollEvents();
    }

    glDeleteVertexArrays(1,&VAO); glDeleteBuffers(1,&VBO);
    glDeleteVertexArrays(1,&hudVAO); glDeleteBuffers(1,&hudVBO);
    glfwTerminate();
    return 0;
}
