#include <kernel.h>
#include <sifrpc.h>
#include <loadfile.h>
#include <libpad.h>
#include <math.h>
#include <stdlib.h>
#include <gsKit.h>
#include <dmaKit.h>
#include "game.h"

#define RGB(r,g,b) GS_SETREG_RGBAQ(r,g,b,0x80,0)
typedef struct { float x, y, z; } V;

static GSGLOBAL *gs;
static char pad_buffer[256] __attribute__((aligned(64)));
static struct padButtonStatus pad;
static float cam_x = 0.0f, t = 0.0f;
/* transformacao do personagem: posicao e giro */
static u64 team;
static V org; static float yc = 1.0f, ys = 0.0f;

static V v(float x, float y, float z) { V p = {x, y, z}; return p; }

/* camera: olha para +z, um pouco inclinada para baixo */
static int project(V p, float *sx, float *sy, int *sz)
{
    float rx = p.x - cam_x, ry = p.y - 7.5f, rz = p.z + 21.0f;
    float d = rz * 0.969f - ry * 0.247f;
    float up = ry * 0.969f + rz * 0.247f;
    if (d < 1.0f) return 0;
    *sx = gs->Width * 0.5f + rx * 680.0f / d;
    *sy = gs->Height * 0.5f - up * 635.0f / d;
    *sz = (int)(60000.0f / d);
    return 1;
}

static void tri(V a, V b, V c, u64 col)
{
    float x1, y1, x2, y2, x3, y3; int z1, z2, z3;
    if (project(a, &x1, &y1, &z1) && project(b, &x2, &y2, &z2) && project(c, &x3, &y3, &z3))
        gsKit_prim_triangle_3d(gs, x1, y1, z1, x2, y2, z2, x3, y3, z3, col);
}
static void quad(V a, V b, V c, V d, u64 col) { tri(a, b, c, col); tri(a, c, d, col); }
static void gtri(V a, V b, V c, u64 ca, u64 cb, u64 cc)
{
    float x1, y1, x2, y2, x3, y3; int z1, z2, z3;
    if (project(a, &x1, &y1, &z1) && project(b, &x2, &y2, &z2) && project(c, &x3, &y3, &z3))
        gsKit_prim_triangle_gouraud_3d(gs, x1, y1, z1, x2, y2, z2, x3, y3, z3, ca, cb, cc);
}
/* a,b em cima com cor "top"; c,d embaixo com cor "bot" */
static void gquad(V a, V b, V c, V d, u64 top, u64 bot)
{
    gtri(a, b, c, top, top, bot); gtri(a, c, d, top, bot, bot);
}

/* ponto local do personagem -> mundo */
static V W(float x, float y, float z)
{
    return v(org.x + 0.7f*(x * yc + z * ys), org.y + 0.7f*y, org.z - 0.7f*(x * ys - z * yc));
}
static void ltri(V a, V b, V c, u64 col) { tri(W(a.x,a.y,a.z), W(b.x,b.y,b.z), W(c.x,c.y,c.z), col); }
static void lquad(V a, V b, V c, V d, u64 col) { ltri(a, b, c, col); ltri(a, c, d, col); }

/* gira em torno do pivo no eixo X (balanco de bracos e pernas) */
static V swing(V p, V pv, float a)
{
    float y = p.y - pv.y, z = p.z - pv.z;
    return v(p.x, pv.y + y * cosf(a) - z * sinf(a), pv.z + y * sinf(a) + z * cosf(a));
}

/* bloco afunilado: base (y0) e topo (y1) com larguras diferentes */
static void block(float x, float z, float y0, float y1, float w0, float d0,
                  float w1, float d1, V pv, float a, int r, int g, int b)
{
    static const int f[6][4] = {{0,1,2,3},{4,5,6,7},{0,1,5,4},{3,2,6,7},{0,3,7,4},{1,2,6,5}};
    static const float light[6] = {0.55f, 1.15f, 1.0f, 0.65f, 0.75f, 0.9f};
    V p[8];
    int i;
    for (i = 0; i < 8; i++) {
        int top = i > 3, k = i & 3;
        float w = top ? w1 : w0, d = top ? d1 : d0;
        p[i] = swing(v(x + ((k == 1 || k == 2) ? w : -w), top ? y1 : y0,
                       z + (k < 2 ? d : -d)), pv, a);
    }
    for (i = 0; i < 6; i++) {
        int cr = r * light[i], cg = g * light[i], cb = b * light[i];
        lquad(p[f[i][0]], p[f[i][1]], p[f[i][2]], p[f[i][3]],
              RGB(cr > 255 ? 255 : cr, cg > 255 ? 255 : cg, cb > 255 ? 255 : cb));
    }
}

/* ---------- MAPA: ilhas de pedra na cachoeira ---------- */
typedef struct { float x0, x1, y, z0, z1; } Plat;
static const Plat plats[] = {
    {-8.0f, -0.6f, 0.0f, -2.5f, 2.5f},
    { 1.4f,  8.0f, 0.0f, -2.2f, 2.5f},
    { 0.2f,  5.8f, 3.8f, -1.5f, 1.8f},
    {-7.6f, -3.6f, 3.0f, -1.3f, 1.3f},
};

static void rock(const Plat *p, float deep)
{
    float cx = (p->x0+p->x1)/2, cz = (p->z0+p->z1)/2, hx = (p->x1-p->x0)/2, hz = (p->z1-p->z0)/2;
    int i;
    for (i = 0; i < 10; i++) {
        float a = i*0.6283f, n = a + 0.6283f, j = (i&1) ? 0.55f : 0.8f, k = (i&1) ? 0.8f : 0.55f;
        V A = v(cx+hx*1.08f*cosf(a), p->y, cz+hz*1.08f*sinf(a));
        V B = v(cx+hx*1.08f*cosf(n), p->y, cz+hz*1.08f*sinf(n));
        V C = v(cx+hx*j*cosf(a), p->y-deep*j, cz+hz*j*sinf(a));
        V D = v(cx+hx*k*cosf(n), p->y-deep*k, cz+hz*k*sinf(n));
        int l = 62 - (int)(22*cosf(a+0.8f)) + (i&1)*12;
        tri(v(cx,p->y,cz), A, B, (i&1) ? RGB(132,124,150) : RGB(116,108,136));
        gquad(A, B, D, C, RGB(l+40, l+32, l+58), RGB(l/2, l/2-4, l/2+14));
        V E = v(A.x, A.y-0.25f-(i%3)*0.12f, A.z-0.03f), F = v(B.x, B.y-0.3f, B.z-0.03f);
        gquad(A, B, F, E, RGB(120,190,80), RGB(50,110,55));
        tri(C, D, v(cx, p->y-deep*1.3f, cz), RGB(l/2, l/2, l/2+14));
    }
}

static void rect(float x0, float y0, float x1, float y1, float z, u64 c)
{
    quad(v(x0,y1,z), v(x1,y1,z), v(x1,y0,z), v(x0,y0,z), c);
}

static void draw_map(void)
{
    int i, k;
    gquad(v(-28,18,10), v(28,18,10), v(28,-14,10), v(-28,-14,10), RGB(90,110,135), RGB(20,24,42));
    for (i = 0; i < 34; i++) {                            /* quedas d'agua */
        float x = -17 + i;
        if (i == 6 || i == 7 || i == 24 || i == 25) continue;        /* frestas de rocha */
        gquad(v(x,18,9.8f), v(x+1.02f,18,9.8f), v(x+1.02f,-14,9.8f), v(x,-14,9.8f),
              (i&1) ? RGB(150,215,240) : RGB(190,235,250), (i&1) ? RGB(30,80,130) : RGB(50,110,160));
        for (k = 0; k < 4; k++) {                         /* espuma caindo */
            float y = 16 - fmodf(t*9 + k*7 + i*3.7f, 28);
            rect(x+0.25f, y, x+0.65f, y+2.4f, 9.6f, RGB(225,245,255));
        }
    }
    for (i = 0; i < 32; i++) {                            /* nevoa */
        float x = -17 + i*1.1f, y = -4 + 0.5f*sinf(t*2+i);
        gtri(v(x-1.4f,-10,7), v(x,y,7), v(x+1.4f,-10,7), RGB(235,250,255), RGB(120,175,205), RGB(235,250,255));
    }
    for (i = 0; i < 4; i++) rock(&plats[i], i < 2 ? 3.5f : 1.8f);
    for (i = 0; i < 9; i++) {                             /* folhas de palmeira */
        float a = -0.4f + i*0.48f, x = cam_x - 8.6f;
        tri(v(x,0.6f,-4), v(x+2.3f*cosf(a), 0.6f+1.4f*sinf(a), -4),
            v(x+1.3f*cosf(a+0.3f), 0.6f+1.2f*sinf(a+0.3f), -4), (i&1) ? RGB(30,120,60) : RGB(60,160,70));
    }
}

/* ---------- VAMPIRO ---------- */
static void draw_vampire(const Fighter *f, float run, float attack)
{
    int gold = f->evolution == EVOLUTION_THREE, i, s;
    int er = gold ? 255 : 230, eg = gold ? 210 : 30, eb = 30;
    u64 lining = team;
    u64 outer = RGB(32,18,48), trim = gold ? RGB(240,190,40) : lining;
    float step = f->grounded ? sinf(t * 11) * 0.8f * run : 0.6f;
    V none = v(0,0,0);

    for (s = -1; s <= 1; s += 2) {      /* pernas e botas */
        V hip = v(0, 1.05f, 0);
        block(s*0.22f, 0, 0.3f, 1.05f, 0.14f,0.15f, 0.18f,0.18f, hip, step*s, 36,30,50);
        block(s*0.22f, 0.07f, 0.0f, 0.42f, 0.19f,0.27f, 0.16f,0.2f, hip, step*s, 24,20,32);
    }
    block(0,0, 1.0f,1.14f, 0.38f,0.24f, 0.38f,0.24f, none,0, gold?220:70, gold?170:50, 40);
    block(0,0, 1.14f,1.95f, 0.34f,0.22f, 0.48f,0.28f, none,0, 40,30,58);
    ltri(v(-0.2f,1.93f,0.3f), v(0.2f,1.93f,0.3f), v(0,1.3f,0.26f), trim);

    for (s = -1; s <= 1; s += 2) {      /* bracos; o direito segura a pa */
        V sh = v(0, 1.85f, 0);
        float a = s > 0 ? -0.5f - attack * 2.2f : -step * s;
        block(s*0.6f, 0, 1.15f,1.9f, 0.1f,0.11f, 0.16f,0.16f, sh, a, 44,32,62);
        block(s*0.6f, 0, 0.92f,1.15f, 0.12f,0.12f, 0.11f,0.11f, sh, a, 212,200,228);
        if (s > 0) {
            block(0.68f,0.55f, 0.99f,1.07f, 0.05f,0.75f, 0.05f,0.75f, sh, a, 110,60,40);
            lquad(swing(v(0.68f,1.03f,1.2f),sh,a), swing(v(0.95f,1.03f,1.55f),sh,a),
                  swing(v(0.68f,1.03f,2.05f),sh,a), swing(v(0.41f,1.03f,1.55f),sh,a), RGB(175,175,200));
        }
        if (gold)                       /* ombreiras pontudas */
            ltri(v(s*0.4f,1.95f,0), v(s*1.0f,2.3f,-0.1f), v(s*0.65f,1.75f,0.2f), trim);
        /* gola alta */
        lquad(v(s*0.12f,1.9f,0.3f), v(s*0.75f,2.65f,-0.1f), v(s*0.45f,2.2f,-0.4f), v(0,1.95f,-0.35f), trim);
        /* orelhas pontudas */
        ltri(v(s*0.5f,2.65f,0), v(s*0.92f,3.05f,-0.08f), v(s*0.5f,2.4f,0), RGB(205,190,222));
    }
    /* cabeca grande (estilo chibi) */
    block(0,0.02f, 1.98f,2.4f, 0.24f,0.26f, 0.52f,0.45f, none,0, 214,202,232);
    block(0,0.02f, 2.4f,3.0f, 0.52f,0.45f, 0.46f,0.4f, none,0, 214,202,232);
    block(0,-0.14f, 2.9f,3.3f, 0.57f,0.44f, 0.3f,0.3f, none,0, 30,20,44);     /* cabelo */
    block(0,-0.42f, 2.2f,2.95f, 0.4f,0.12f, 0.55f,0.15f, none,0, 30,20,44);
    ltri(v(-0.45f,2.98f,0.47f), v(0.45f,2.98f,0.47f), v(0,2.7f,0.5f), RGB(30,20,44)); /* bico de viuva */
    ltri(v(-0.3f,3.2f,0.2f), v(0.15f,3.62f,0.35f), v(0.4f,3.15f,0.2f), RGB(48,32,70)); /* topete */
    for (s = -1; s <= 1; s += 2) {
        lquad(v(s*0.1f,2.52f,0.49f), v(s*0.36f,2.62f,0.49f), v(s*0.34f,2.48f,0.49f), v(s*0.14f,2.43f,0.49f), RGB(er,eg,eb));
        ltri(v(s*0.05f,2.6f,0.5f), v(s*0.42f,2.76f,0.5f), v(s*0.4f,2.68f,0.5f), RGB(20,12,30));
    }
    lquad(v(-0.12f,2.2f,0.44f), v(0.12f,2.2f,0.44f), v(0.1f,2.15f,0.43f), v(-0.1f,2.15f,0.43f), RGB(90,30,60));

    for (i = 0; i < 5; i++) {           /* capa em tiras, balancando */
        float a = (i - 2) / 2.5f, b = (i - 1) / 2.5f;
        float back = -0.55f - run * 0.8f + sinf(t * 7 + i) * 0.1f;
        float hem = 0.2f + run * 0.5f + ((i & 1) ? 0.18f : 0.0f);
        V p = v(a*0.6f,1.95f,-0.32f), q = v(b*0.6f,1.95f,-0.32f);
        V r = v(b*1.5f,hem,back), u = v(a*1.5f,hem,back);
        lquad(p, q, r, u, outer);
        p.z += 0.03f; q.z += 0.03f; r.z += 0.03f; u.z += 0.03f;
        lquad(p, q, r, u, lining);
    }
}

static void draw_aura(const Fighter *f)
{
    u64 c = f->evolution == EVOLUTION_BASIC ? GS_SETREG_RGBAQ(110,30,255,0x30,0)
          : f->evolution == EVOLUTION_TWO   ? GS_SETREG_RGBAQ(255,20,50,0x30,0)
                                            : GS_SETREG_RGBAQ(255,190,20,0x38,0);
    int i;
    for (i = 0; i < 11; i++) {
        float x = (i - 5) * 0.23f;
        float h = 4.2f - fabsf(x) * 1.8f + sinf(t * 13 + i * 2.3f) * 0.45f;
        tri(v(org.x+0.7f*(x-0.35f), org.y, org.z+0.7f), v(org.x+0.8f*x, org.y+0.7f*h, org.z+0.7f),
            v(org.x+0.7f*(x+0.35f), org.y, org.z+0.7f), c);
    }
}

static void bats(float time_left)
{
    int i;
    for (i = 0; i < 16; i++) {
        float a = i * 0.79f + t * 4, r = 1.2f + (1.2f - time_left) * 4 + (i % 3) * 0.5f;
        V p = v(org.x + cosf(a)*r, org.y + 1.5f + sinf(a*1.7f)*1.3f, org.z + sinf(a)*r*0.4f);
        float w = 0.25f + 0.2f * sinf(t * 25 + i);
        u64 c = RGB(150,70,230);
        tri(p, v(p.x-0.55f, p.y+w, p.z), v(p.x-0.2f, p.y-0.15f, p.z), c);
        tri(p, v(p.x+0.55f, p.y+w, p.z), v(p.x+0.2f, p.y-0.15f, p.z), c);
    }
}

/* ---------- JOGO ---------- */
void fighter_reset(Fighter *f)
{
    *f = (Fighter){0};
    f->x = -4.0f; f->y = 6.0f; f->facing = 1; f->health = 100;
}

void fighter_update(Fighter *f, float dt)
{
    float old = f->y;
    int i;
    f->x += f->velocity_x * dt;
    f->z += f->velocity_z * dt;
    f->velocity_y -= 24.0f * dt;
    f->y += f->velocity_y * dt;
    f->grounded = 0;
    for (i = 0; i < 4; i++) {
        const Plat *p = &plats[i];
        if (f->velocity_y <= 0 && old >= p->y && f->y <= p->y &&
            f->x >= p->x0 && f->x <= p->x1 && f->z >= p->z0 && f->z <= p->z1) {
            f->y = p->y; f->velocity_y = 0; f->grounded = 1; f->jump_count = 0;
        }
    }
    
}

static Fighter f[4];
static float yaw[4], atk[4], spc[4], dsh[4], stun[4], clock_left;
static int score[4];

static void box2(float x, float y, float w, float h, u64 c)
{
    gsKit_prim_sprite(gs, x, y, x+w, y+h, 65000, c);
}
static void digit(float x, float y, int n)
{
    static const unsigned char seg[10] = {0x3F,0x06,0x5B,0x4F,0x66,0x6D,0x7D,0x07,0x7F,0x6F};
    static const signed char r[7][4] = {{0,0,12,3},{9,0,3,11},{9,9,3,11},{0,17,12,3},{0,9,3,11},{0,0,3,11},{0,9,12,3}};
    int i;
    for (i = 0; i < 7; i++)
        if (seg[n] & (1 << i)) box2(x+r[i][0], y+r[i][1], r[i][2], r[i][3], RGB(255,255,255));
}
static const u8 cor[4][3] = {{200,25,45},{240,170,20},{30,180,210},{60,190,70}};

static void shadow(const Fighter *p)
{
    float g = -100;
    int i;
    for (i = 0; i < 4; i++)
        if (p->x >= plats[i].x0 && p->x <= plats[i].x1 && plats[i].y <= p->y + 0.1f && plats[i].y > g)
            g = plats[i].y;
    if (g < -50) return;
    for (i = 0; i < 8; i++) {
        float a = i * 0.7854f, n = a + 0.7854f;
        tri(v(p->x, g+0.03f, 0), v(p->x+0.65f*cosf(a), g+0.03f, 0.5f*sinf(a)),
            v(p->x+0.65f*cosf(n), g+0.03f, 0.5f*sinf(n)), RGB(48,42,66));
    }
}
static void hud(void)
{
    int i, s = (int)clock_left;
    float y = gs->Height - 56;
    digit(284, 30, s/60); box2(302,35,3,3,RGB(255,255,255)); box2(302,43,3,3,RGB(255,255,255));
    digit(310, 30, (s%60)/10); digit(326, 30, s%10);
    for (i = 0; i < 4; i++) {
        float x = 40 + i*145;
        box2(x, y, 36, 36, RGB(cor[i][0],cor[i][1],cor[i][2]));
        box2(x+8, y+8, 20, 24, RGB(214,202,232)); box2(x+6, y+4, 24, 9, RGB(30,20,44));
        box2(x+11, y+17, 5, 3, RGB(200,20,20)); box2(x+20, y+17, 5, 3, RGB(200,20,20));
        box2(x+40, y+2, 84, 9, RGB(30,30,30));
        box2(x+42, y+4, 0.8f*f[i].health, 5, RGB(255,120,20));
        box2(x+40, y+13, 64, 23, RGB(25,25,30));
        if (score[i] > 9) digit(x+52, y+15, score[i]/10 % 10);
        digit(x+68, y+15, score[i] % 10);
    }
}

static void respawn(int i)
{
    fighter_reset(&f[i]);
    f[i].x = (i & 1) ? 3.0f + i : -3.0f - i;
    f[i].z = 0; yaw[i] = (i & 1) ? -2.1f : 2.1f;
    stun[i] = atk[i] = spc[i] = dsh[i] = 0;
}
static void restart(void)
{
    int i;
    for (i = 0; i < 4; i++) { respawn(i); score[i] = 0; }
    clock_left = 150;
}
static void strike(int me, float range, int damage, int front)
{
    int i;
    for (i = 0; i < 4; i++) {
        float dx = f[i].x - f[me].x, dz = f[i].z - f[me].z, d = sqrtf(dx*dx + dz*dz);
        if (i == me || d > range || fabsf(f[i].y - f[me].y) > 1.8f) continue;
        if (front && d > 0.4f && dx*sinf(yaw[me]) + dz*cosf(yaw[me]) < 0) continue;
        f[i].health -= damage;
        stun[i] = 0.3f;
        f[i].velocity_x = dx >= 0 ? 6 : -6;
        f[i].velocity_z = 0;
        f[i].velocity_y = 6;
        if (f[i].health <= 0) { score[me]++; respawn(i); }
    }
}
static int ground_at(float x, float z, float y)
{
    int i;
    for (i = 0; i < 4; i++)
        if (x >= plats[i].x0 && x <= plats[i].x1 && z >= plats[i].z0 && z <= plats[i].z1 && plats[i].y <= y + 0.1f)
            return 1;
    return 0;
}

static void pad_init(void)
{
    SifLoadModule("rom0:SIO2MAN", 0, NULL);
    SifLoadModule("rom0:PADMAN", 0, NULL);
    padInit(0);
    padPortOpen(0, 0, pad_buffer);
}

static void video_init(void)
{
    gs = gsKit_init_global_custom(1024 * 1024, 256 * 1024);
    gs->PSM = GS_PSM_CT24;
    gs->PSMZ = GS_PSMZ_16S;
    gs->DoubleBuffering = GS_SETTING_ON;
    gs->ZBuffering = GS_SETTING_ON;
    gs->PrimAlphaEnable = GS_SETTING_OFF; /* so a aura usa brilho */
    dmaKit_init(D_CTRL_RELE_OFF, D_CTRL_MFD_OFF, D_CTRL_STS_UNSPEC,
                D_CTRL_STD_OFF, D_CTRL_RCYC_8, 1 << DMA_CHANNEL_GIF);
    dmaKit_chan_init(DMA_CHANNEL_GIF);
    gsKit_init_screen(gs);
    gsKit_mode_switch(gs, GS_ONESHOT);
    gsKit_set_test(gs, GS_ZTEST_ON);
    gsKit_set_primalpha(gs, GS_SETREG_ALPHA(0, 2, 0, 1, 0), 0); /* brilho aditivo */
}

int main(void)
{
    int i, j;
    u16 old = 0;
    int analog_set = 0;
    
    const float dt = 1.0f / 60.0f;

    SifInitRpc(0);
    pad_init();
    video_init();
    restart();

    while (1) {
        u16 held = 0, hit = 0;
        float mx = 0, len;
        int st = padGetState(0, 0);

        if (st == PAD_STATE_STABLE && !analog_set) {
            padSetMainMode(0, 0, PAD_MMODE_DUALSHOCK, PAD_MMODE_LOCK);
            analog_set = 1;
        } else if ((st == PAD_STATE_STABLE || st == PAD_STATE_FINDCTP1) && padRead(0, 0, &pad)) {
            held = 0xffff ^ pad.btns;
            hit = held & ~old;
            old = held;
            if ((pad.mode >> 4) == 7) {
                if (abs(pad.ljoy_h - 128) > 40) mx = (pad.ljoy_h - 128) / 127.0f;
                
            }
        }
        if (held & PAD_LEFT) mx = -1;
        if (held & PAD_RIGHT) mx = 1;
                        if (hit & PAD_START) restart();
        for (i = 0; i < 4 && clock_left > 0; i++) {
            Fighter *p = &f[i];
            float ax = mx, az = 0;
            int jump = 0, a = 0, sp = 0, da = 0;
            if (i == 0) {
                jump = hit & PAD_CROSS; a = hit & PAD_SQUARE;
                sp = hit & PAD_TRIANGLE; da = hit & PAD_R1;
                if (hit & PAD_L1) p->evolution = (Evolution)((p->evolution + 1) % 3);
            } else {                                /* adversarios: perseguem o mais perto */
                float best = 1000, dx = 0, dz = 0, dy = 0;
                for (j = 0; j < 4; j++) {
                    float d = fabsf(f[j].x-p->x) + fabsf(f[j].y-p->y) + fabsf(f[j].z-p->z);
                    if (j != i && d < best) { best = d; dx = f[j].x-p->x; dy = f[j].y-p->y; dz = f[j].z-p->z; }
                }
                ax = fabsf(dx) > 1.0f ? (dx > 0 ? 0.5f : -0.5f) : 0;
                az = 0; (void)dz;
                a = best < 1.6f && rand() % 40 == 0;
                jump = (p->grounded && ((dy > 1.5f && rand() % 30 == 0) ||
                        !ground_at(p->x + ax*1.5f, p->z, p->y))) ||
                       (!p->grounded && p->velocity_y < -3 && !ground_at(p->x, p->z, p->y));
            }
            len = sqrtf(ax*ax + az*az);
            if (len > 1) { ax /= len; az /= len; len = 1; }
            if (stun[i] > 0) stun[i] -= dt;
            else {
                if (ax != 0) yaw[i] = ax > 0 ? 2.1f : -2.1f;
                
                p->velocity_x = ax * 6.0f; p->velocity_z = az * 5.0f;
                if (jump && (p->grounded || p->jump_count < 2)) {
                    p->jump_count = p->grounded ? 1 : 2;
                    p->velocity_y = 12.0f;
                }
                if (a && atk[i] <= 0) { atk[i] = 1; strike(i, 1.8f, 10, 1); }
                if (sp && spc[i] <= 0) { spc[i] = 1.2f; strike(i, 3.5f, 25, 0); }
                if (da && dsh[i] <= 0) dsh[i] = 0.2f;
                if (dsh[i] > 0) {
                    p->velocity_x = sinf(yaw[i]) * 18.0f; p->velocity_z = 0;
                    dsh[i] -= dt;
                }
            }
            fighter_update(p, dt);
            if (p->y < -8.0f) { if (score[i] > 0) score[i]--; respawn(i); }
            if (atk[i] > 0) atk[i] -= dt * 3.5f;
            if (spc[i] > 0) spc[i] -= dt;
        }
        if (clock_left > 0) clock_left -= dt;
        if (clock_left < 0) clock_left = 0;
        t += dt;
        cam_x += (f[0].x * 0.4f - cam_x) * 0.08f;

        gsKit_clear(gs, RGB(46,54,70));
        draw_map();
        for (i = 0; i < 4; i++) {
            shadow(&f[i]);
            org = v(f[i].x, f[i].y, f[i].z);
            yc = cosf(yaw[i]); ys = sinf(yaw[i]);
            team = RGB(cor[i][0],cor[i][1],cor[i][2]);
            draw_vampire(&f[i], fabsf(f[i].velocity_x) + fabsf(f[i].velocity_z) > 0.5f,
                         atk[i] > 0 ? sinf(atk[i] * 3.1416f) : 0);
            if (spc[i] > 0) bats(spc[i]);
        }
        org = v(f[0].x, f[0].y, f[0].z);
        gs->PrimAlphaEnable = GS_SETTING_ON;
        draw_aura(&f[0]);
        gs->PrimAlphaEnable = GS_SETTING_OFF;
        hud();
        gsKit_queue_exec(gs);
        gsKit_sync_flip(gs);
    }
    return 0;
}
