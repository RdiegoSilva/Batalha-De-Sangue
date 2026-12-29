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
static V org; static float yc = 1.0f, ys = 0.0f;

static V v(float x, float y, float z) { V p = {x, y, z}; return p; }

/* camera: olha para +z, um pouco inclinada para baixo */
static int project(V p, float *sx, float *sy, int *sz)
{
    float rx = p.x - cam_x, ry = p.y - 6.0f, rz = p.z + 15.0f;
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

/* ponto local do personagem -> mundo */
static V W(float x, float y, float z)
{
    return v(org.x + x * yc + z * ys, org.y + y, org.z - x * ys + z * yc);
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

/* ---------- MAPA: patio de castelo gotico ---------- */
typedef struct { float x0, x1, y, z0, z1; } Plat;
static const Plat plats[] = {
    {-9.0f, 9.0f, 0.0f, -3.0f, 3.0f},
    {-7.0f, -3.5f, 2.6f, -1.2f, 1.2f},
    { 3.5f,  7.0f, 2.6f, -1.2f, 1.2f},
    {-1.8f,  1.8f, 4.8f, -1.2f, 1.2f},
};

static void slab(const Plat *p, float thick)
{
    float x, z, y = p->y, b = y - thick;
    int i = 0, j;
    for (x = p->x0; x < p->x1 - 0.01f; x += 1.0f, i++) {
        float xe = x + 1.0f > p->x1 ? p->x1 : x + 1.0f;
        for (z = p->z0, j = 0; z < p->z1 - 0.01f; z += 1.2f, j++)
            quad(v(x,y,z), v(xe,y,z), v(xe,y,z+1.2f), v(x,y,z+1.2f),
                 ((i + j) & 1) ? RGB(78,70,96) : RGB(102,92,122));
        quad(v(x,y,p->z0), v(xe,y,p->z0), v(xe,b,p->z0), v(x,b,p->z0),
             (i & 1) ? RGB(48,40,64) : RGB(60,50,78));
    }
    quad(v(p->x0,y,p->z0), v(p->x0,y,p->z1), v(p->x0,b,p->z1), v(p->x0,b,p->z0), RGB(36,30,50));
    quad(v(p->x1,y,p->z0), v(p->x1,y,p->z1), v(p->x1,b,p->z1), v(p->x1,b,p->z0), RGB(36,30,50));
}

static void draw_map(void)
{
    int i;
    for (i = 0; i < 20; i++) {          /* lua cheia */
        float a = i * 0.31416f, n = a + 0.31416f;
        tri(v(7,11,14), v(7+2*cosf(a),11+2*sinf(a),14), v(7+2*cosf(n),11+2*sinf(n),14), RGB(225,220,190));
    }
    quad(v(-14,3,9), v(14,3,9), v(14,-4,9), v(-14,-4,9), RGB(34,22,54));
    for (i = -6; i <= 6; i++) {         /* ameias */
        float x = i * 2.2f;
        quad(v(x-0.6f,3.8f,9), v(x+0.6f,3.8f,9), v(x+0.6f,3,9), v(x-0.6f,3,9), RGB(34,22,54));
    }
    for (i = -1; i <= 1; i++) {         /* torres com janelas */
        float x = i * 9.0f, h = i ? 7.0f : 5.5f;
        quad(v(x-1.4f,h,8.8f), v(x+1.4f,h,8.8f), v(x+1.4f,-4,8.8f), v(x-1.4f,-4,8.8f), RGB(46,32,70));
        tri(v(x-1.8f,h,8.7f), v(x,h+3,8.7f), v(x+1.8f,h,8.7f), RGB(90,20,40));
        quad(v(x-0.3f,h-1,8.6f), v(x+0.3f,h-1,8.6f), v(x+0.3f,h-2.2f,8.6f), v(x-0.3f,h-2.2f,8.6f), RGB(255,170,60));
    }
    slab(&plats[0], 1.6f);
    for (i = 1; i < 4; i++) slab(&plats[i], 0.45f);
    for (i = -1; i <= 1; i += 2) {      /* pilares com fogo roxo */
        float x = i * 8.4f, h = 2.3f + 0.2f * sinf(t * 9 + i);
        quad(v(x-0.35f,1.6f,2.6f), v(x+0.35f,1.6f,2.6f), v(x+0.35f,0,2.6f), v(x-0.35f,0,2.6f), RGB(90,82,104));
        tri(v(x-0.4f,1.6f,2.5f), v(x,h+0.4f,2.5f), v(x+0.4f,1.6f,2.5f), RGB(170,60,255));
    }
}

/* ---------- VAMPIRO ---------- */
static void draw_vampire(const Fighter *f, float run, float attack)
{
    int gold = f->evolution == EVOLUTION_THREE, i, s;
    int er = gold ? 255 : 230, eg = gold ? 210 : 30, eb = 30;
    u64 lining = f->evolution == EVOLUTION_TWO ? RGB(215,20,45) : RGB(150,18,40);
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
        tri(v(org.x+x-0.35f, org.y, org.z+0.7f), v(org.x+x*1.15f, org.y+h, org.z+0.7f),
            v(org.x+x+0.35f, org.y, org.z+0.7f), c);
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
    f->grounded = 1; f->facing = 1; f->health = 100;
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
    if (f->y < -10.0f) fighter_reset(f);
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
    Fighter f;
    u16 old = 0;
    int analog_set = 0;
    float yaw = 2.6f, run = 0, attack = 0, special = 0, dash = 0;
    const float dt = 1.0f / 60.0f;

    SifInitRpc(0);
    pad_init();
    video_init();
    fighter_reset(&f);

    while (1) {
        u16 held = 0, hit = 0;
        float mx = 0, mz = 0, len;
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
                if (abs(pad.ljoy_v - 128) > 40) mz = (128 - pad.ljoy_v) / 127.0f;
            }
        }
        if (held & PAD_LEFT) mx = -1;
        if (held & PAD_RIGHT) mx = 1;
        if (held & PAD_UP) mz = 1;
        if (held & PAD_DOWN) mz = -1;
        len = sqrtf(mx*mx + mz*mz);
        if (len > 1) { mx /= len; mz /= len; len = 1; }
        if (len > 0) yaw = atan2f(mx, mz);
        run = len;

        if (hit & PAD_START) fighter_reset(&f);
        if ((hit & PAD_CROSS) && (f.grounded || f.jump_count < 2)) {
            f.jump_count = f.grounded ? 1 : 2;
            f.velocity_y = 11.0f;
        }
        if ((hit & PAD_SQUARE) && attack <= 0) attack = 1;
        if ((hit & PAD_TRIANGLE) && special <= 0) special = 1.2f;
        if ((hit & PAD_R1) && dash <= 0) dash = 0.2f;
        if (hit & PAD_L1) f.evolution = (Evolution)((f.evolution + 1) % 3);

        f.velocity_x = mx * 6.0f;
        f.velocity_z = mz * 5.0f;
        if (dash > 0) {
            f.velocity_x = sinf(yaw) * 18.0f;
            f.velocity_z = cosf(yaw) * 18.0f;
            run = 1.4f;
            dash -= dt;
        }
        fighter_update(&f, dt);
        t += dt;
        if (attack > 0) attack -= dt * 3.5f;
        if (special > 0) special -= dt;
        cam_x += (f.x * 0.55f - cam_x) * 0.08f;

        org = v(f.x, f.y, f.z);
        yc = cosf(yaw); ys = sinf(yaw);

        gsKit_clear(gs, RGB(14, 8, 30));
        draw_map();
        draw_vampire(&f, run, attack > 0 ? sinf(attack * 3.1416f) : 0);
        if (special > 0) bats(special);
        gs->PrimAlphaEnable = GS_SETTING_ON;
        draw_aura(&f);
        gs->PrimAlphaEnable = GS_SETTING_OFF;
        gsKit_queue_exec(gs);
        gsKit_sync_flip(gs);
    }
    return 0;
}
