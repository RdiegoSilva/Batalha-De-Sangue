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
static int ink; /* 1 = desenhando o contorno */
#define GLOW(r,g,b,a) GS_SETREG_RGBAQ(r,g,b,a,0)
static V org; static float yc = 1.0f, ys = 0.0f;

static V v(float x, float y, float z) { V p = {x, y, z}; return p; }

/* camera: olha para +z, um pouco inclinada para baixo */
static int project(V p, float *sx, float *sy, int *sz)
{
    float rx = p.x - cam_x, ry = p.y - 9.0f, rz = p.z + 27.0f;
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
static V WI(V p) { V q = W(p.x, p.y, p.z); if (ink) q.z += 0.3f; return q; }
static void ltri(V a, V b, V c, u64 col) { tri(WI(a), WI(b), WI(c), ink ? RGB(8,4,14) : col); }
static void lquad(V a, V b, V c, V d, u64 col) { ltri(a, b, c, col); ltri(a, c, d, col); }

/* gira em torno do pivo no eixo X (balanco de bracos e pernas) */
static V swing(V p, V pv, float a)
{
    float y = p.y - pv.y, z = p.z - pv.z;
    return v(p.x, pv.y + y * cosf(a) - z * sinf(a), pv.z + y * sinf(a) + z * cosf(a));
}

/* cor com luz pela normal local (nx,ny,nz) */
static u64 lit(int r, int g, int b, float nx, float ny, float nz)
{
    float k = 0.85f - 0.3f*(nx*yc + nz*ys) + 0.35f*ny - 0.45f*(nz*yc - nx*ys);
    if (ink) return RGB(8,4,14);
    if (k < 0.45f) k = 0.45f;
    r *= k; g *= k; b *= k;
    return RGB(r > 255 ? 255 : r, g > 255 ? 255 : g, b > 255 ? 255 : b);
}
/* senos prontos: evita milhares de sinf/cosf por quadro */
static const float CS[9] = {1, 0.7071f, 0, -0.7071f, -1, -0.7071f, 0, 0.7071f, 1};
static const float SN[9] = {0, 0.7071f, 1, 0.7071f, 0, -0.7071f, -1, -0.7071f, 0};
static const float LC[5] = {0, 0.7071f, 1, 0.7071f, 0};
static const float LS[5] = {-1, -0.7071f, 0, 0.7071f, 1};

static V rot(float x, float y, float z, V pv, float c, float s)
{
    y -= pv.y; z -= pv.z;
    return v(x, pv.y + y*c - z*s, pv.z + y*s + z*c);
}
/* membro arredondado de 6 lados */
static void block(float x, float z, float y0, float y1, float w0, float d0,
                  float w1, float d1, V pv, float a, int r, int g, int b)
{
    static const float C[7] = {1, 0.5f, -0.5f, -1, -0.5f, 0.5f, 1};
    static const float S[7] = {0, 0.866f, 0.866f, 0, -0.866f, -0.866f, 0};
    float e = ink ? 0.06f : 0.0f, c = cosf(a), sn = sinf(a);
    V top = rot(x, y1+e, z, pv, c, sn);
    u64 up = lit(r,g,b,0,1,0);
    int i;
    for (i = 0; i < 6; i++) {
        V A = rot(x+(w1*1.15f+e)*C[i],   y1+e, z+(d1*1.15f+e)*S[i],   pv, c, sn);
        V B = rot(x+(w1*1.15f+e)*C[i+1], y1+e, z+(d1*1.15f+e)*S[i+1], pv, c, sn);
        V E = rot(x+(w0*1.15f+e)*C[i+1], y0-e, z+(d0*1.15f+e)*S[i+1], pv, c, sn);
        V D = rot(x+(w0*1.15f+e)*C[i],   y0-e, z+(d0*1.15f+e)*S[i],   pv, c, sn);
        u64 k0 = lit(r,g,b,C[i],0,S[i]), k1 = lit(r,g,b,C[i+1],0,S[i+1]);
        V wa = WI(A), we = WI(E);
        gtri(wa, WI(B), we, k0, k1, k1);
        gtri(wa, we, WI(D), k0, k1, k0);
        ltri(top, A, B, up);
    }
}
static void ball(float y, float z, float rx, float ry, float rz, int r, int g, int b)
{
    int i, j, k;
    if (ink) { rx += 0.07f; ry += 0.07f; rz += 0.07f; }
    for (j = 0; j < 4; j++)
        for (i = 0; i < 8; i++) {
            V p[4]; u64 c[4];
            for (k = 0; k < 4; k++) {
                int u = i + (k==1||k==2), q = j + (k>1);
                float nx = LC[q]*CS[u], ny = LS[q], nz = LC[q]*SN[u];
                p[k] = WI(v(rx*nx, y + ry*ny, z + rz*nz));
                c[k] = lit(r,g,b,nx,ny,nz);
            }
            gtri(p[0],p[1],p[2], c[0],c[1],c[2]); gtri(p[0],p[2],p[3], c[0],c[2],c[3]);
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
        for (k = 0; k < 2; k++) {                         /* espuma caindo */
            float y = 16 - fmodf(t*9 + k*14 + i*3.7f, 28);
            rect(x+0.25f, y, x+0.65f, y+2.4f, 9.6f, RGB(225,245,255));
        }
    }
    for (i = 0; i < 32; i++) {                            /* nevoa */
        float x = -17 + i*1.1f, y = -4 + 0.5f*sinf(t*2+i);
        gtri(v(x-1.4f,-10,7), v(x,y,7), v(x+1.4f,-10,7), RGB(235,250,255), RGB(120,175,205), RGB(235,250,255));
    }
    for (i = 0; i < 4; i++) rock(&plats[i], i < 2 ? 3.5f : 1.8f);
    for (i = 0; i < 9; i++) {                             /* folhas de palmeira */
        float a = -0.4f + i*0.48f, x = cam_x - 11.0f;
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
    ball(2.6f, 0.02f, 0.52f,0.56f,0.46f, 222,208,236);
    ball(2.94f,-0.12f, 0.57f,0.4f,0.5f, 44,30,66);     /* cabelo */
    block(0,-0.42f, 2.2f,2.95f, 0.3f,0.1f, 0.45f,0.14f, none,0, 40,26,60);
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

/* ---------- EFEITOS (brilho aditivo) ---------- */
static void disc(float x, float y, float z, float rx, float ry, u64 in, u64 out)
{
    int i;
    for (i = 0; i < 12; i++) {
        float a = i*0.5236f, n = a + 0.5236f;
        gtri(v(x,y,z), v(x+rx*cosf(a), y+ry*sinf(a), z), v(x+rx*cosf(n), y+ry*sinf(n), z), in, out, out);
    }
}
static void draw_aura(const Fighter *f)
{
    int two = f->evolution == EVOLUTION_TWO, r = two ? 255 : 255, g = two ? 30 : 190, b = two ? 60 : 30, i;
    disc(f->x, f->y+1.3f, 0.6f, 1.8f, 2.4f, GLOW(r,g,b,0x40), GLOW(r,g,b,0));
    for (i = 0; i < 13; i++) {
        float x = (i-6)*0.16f, p = fmodf(t*2.5f + i*0.37f, 1.0f);
        float h = 3.6f - fabsf(x)*1.6f + sinf(t*13 + i*2.3f)*0.5f;
        gtri(v(f->x+x-0.25f, f->y, 0.5f), v(f->x+x*1.4f, f->y+h, 0.5f), v(f->x+x+0.25f, f->y, 0.5f),
             GLOW(r,g,b,0x50), GLOW(r,g,b,0), GLOW(r,g,b,0x50));
        disc(f->x + x*1.3f, f->y + p*3.5f, -0.6f, 0.08f, 0.14f, GLOW(255,255,200,(int)(0x70*(1-p))), GLOW(r,g,b,0));
    }
}
static void slash(const Fighter *f, float dir, float k)
{
    int i;
    for (i = 0; i < 10; i++) {
        float a = 1.9f - i*0.32f*(1.3f-k), n = a - 0.32f*(1.3f-k);
        int al = 0x80 - i*12 > 0 ? 0x10 + i*11 : 0x10;
        V A = v(f->x+dir*2.0f*cosf(a), f->y+1.1f+1.7f*sinf(a), -0.7f), B = v(f->x+dir*2.0f*cosf(n), f->y+1.1f+1.7f*sinf(n), -0.7f);
        V C = v(f->x+dir*1.1f*cosf(n), f->y+1.1f+0.9f*sinf(n), -0.7f), D = v(f->x+dir*1.1f*cosf(a), f->y+1.1f+0.9f*sinf(a), -0.7f);
        gtri(A, B, C, GLOW(230,210,255,al), GLOW(230,210,255,al), GLOW(120,40,255,0));
        gtri(A, C, D, GLOW(230,210,255,al), GLOW(120,40,255,0), GLOW(120,40,255,0));
    }
}
static void bats(float time_left)
{
    int i;
    for (i = 0; i < 18; i++) {
        float a = i*0.7f + t*5, r = 1.0f + (1.2f-time_left)*3 + (i%3)*0.4f;
        V p = v(org.x + cosf(a)*r, org.y + 1.3f + sinf(a*1.7f)*1.2f, sinf(a)*r*0.4f - 0.5f);
        float w = 0.2f + 0.2f*sinf(t*25 + i);
        disc(p.x, p.y, p.z, 0.45f, 0.45f, GLOW(150,50,255,0x45), GLOW(150,50,255,0));
        tri(p, v(p.x-0.55f,p.y+w,p.z), v(p.x-0.2f,p.y-0.18f,p.z), GLOW(190,120,255,0x80));
        tri(p, v(p.x+0.55f,p.y+w,p.z), v(p.x+0.2f,p.y-0.18f,p.z), GLOW(190,120,255,0x80));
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
static int score[4], guard[4], paused, item, dif = 1, help;
static float form[4];              /* tempo restante transformado */
#define ORBS 5
static const float orb[ORBS][2] = {{-6,0.9f},{-2,0.9f},{4,0.9f},{3,4.7f},{-5.6f,3.9f}};
static float orb_wait[ORBS];
static struct { float x, y, life; } fx[8];
static int fx_next;
static void burst(float x, float y)
{
    fx[fx_next].x = x; fx[fx_next].y = y; fx[fx_next].life = 0.4f;
    fx_next = (fx_next + 1) % 8;
}
#define DROPS 16
static struct { float x, y, vx, vy, life; } drop[DROPS];
static int drop_next;
static void spill(float x, float y)
{
    int i = drop_next;
    drop_next = (drop_next + 1) % DROPS;
    drop[i].x = x; drop[i].y = y + 1.2f;
    drop[i].vx = (rand() % 81 - 40) / 10.0f; drop[i].vy = 7.0f; drop[i].life = 8.0f;
}
static void transform(int i)
{
    if (f[i].energy < 100 || f[i].evolution == EVOLUTION_THREE) return;
    f[i].evolution = (Evolution)(f[i].evolution + 1);
    f[i].energy = 0; form[i] = 15; burst(f[i].x, f[i].y + 1.2f);
}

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
        box2(x+40, y+39, 84, 8, RGB(30,30,30));
        box2(x+42, y+41, 0.8f*f[i].energy, 4, (f[i].energy >= 100 && fmodf(t,0.3f) < 0.15f) ? RGB(255,255,255) : RGB(30,140,255));
        if (score[i] > 9) digit(x+52, y+15, score[i]/10 % 10);
        digit(x+68, y+15, score[i] % 10);
    }
}

static void respawn(int i)
{
    fighter_reset(&f[i]);
    f[i].x = (i & 1) ? 3.0f + i : -3.0f - i;
    f[i].z = 0; yaw[i] = (i & 1) ? -2.1f : 2.1f;
    stun[i] = atk[i] = spc[i] = dsh[i] = form[i] = 0;
    guard[i] = 0;
}
static void restart(void)
{
    int i;
    for (i = 0; i < 4; i++) { respawn(i); score[i] = 0; }
    for (i = 0; i < DROPS; i++) drop[i].life = 0;
    clock_left = 150;
}
static void strike(int me, float range, int damage, int front)
{
    int i;
    for (i = 0; i < 4; i++) {
        float dx = f[i].x - f[me].x, dz = f[i].z - f[me].z, d = sqrtf(dx*dx + dz*dz);
        if (i == me || d > range || fabsf(f[i].y - f[me].y) > 1.8f) continue;
        if (front && d > 0.4f && dx*sinf(yaw[me]) + dz*cosf(yaw[me]) < 0) continue;
        if (guard[i]) {
            f[i].health = f[i].health > 2 ? f[i].health - 2 : 1;
            burst(f[i].x, f[i].y + 1.3f);
            continue;
        }
        f[i].health -= damage + 5*f[me].evolution;
        burst(f[i].x, f[i].y + 1.3f);
        spill(f[i].x, f[i].y);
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

/* letras 3x5 (A-Z), uma linha por digito octal */
static void text(float x, float y, const char *s, u64 c)
{
    static const unsigned short L[26] = {
        025755,065656,034443,065556,074647,074644,034553,055755,072227,011152,055655,044447,057755,
        065555,025552,065644,025573,065655,034216,072222,055557,055552,055775,055255,055222,071247};
    int i;
    for (; *s; s++, x += 16)
        if ((*s >= 'A' && *s <= 'Z') || *s == '1')
            for (i = 0; i < 15; i++)
                if ((*s == '1' ? 026227 : L[*s - 'A']) & (1 << (14 - i))) box2(x + (i%3)*4, y + (i/3)*4, 4, 4, c);
}
static void menu(void)
{
    static const char *nome[3] = {"FACIL", "NORMAL", "DIFICIL"};
    static const char *ajuda[7] = {"X BATE", "TRIANGULO PULA", "QUADRADO DASH", "BOLA SUPER FINAL",
                                   "R1 TRANSFORMA", "L1 DEFESA", "X VOLTA"};
    static const char *op[4] = {"CONTINUAR", "REINICIAR", "DIFICULDADE", "CONTROLES"};
    int i;
    box2(150, 80, 340, 270, RGB(150,60,220));
    box2(154, 84, 332, 262, RGB(18,10,32));
    if (help) {
        for (i = 0; i < 7; i++) text(180, 100 + i*34, ajuda[i], RGB(255,255,255));
        return;
    }
    text(272, 102, "PAUSA", RGB(255,200,40));
    for (i = 0; i < 4; i++)
        text(210, 150 + i*40, op[i], i == item ? RGB(255,200,40) : RGB(170,160,190));
    box2(184, 154 + item*40, 12, 12, RGB(255,200,40));
    text(252, 312, nome[dif], RGB(120,200,255));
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
    gs = gsKit_init_global_custom(3 * 1024 * 1024, 256 * 1024);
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
                        if (hit & PAD_START) { paused = !paused; item = 0; help = 0; }
        else if (paused) {
            if (help) { if (hit & PAD_CROSS) help = 0; }
            else {
                if (hit & PAD_UP) item = (item + 3) % 4;
                if (hit & PAD_DOWN) item = (item + 1) % 4;
                if (hit & PAD_CROSS) {
                    if (item == 0) paused = 0;
                    if (item == 1) { restart(); paused = 0; }
                    if (item == 2) dif = (dif + 1) % 3;
                    if (item == 3) help = 1;
                }
            }
            hit = 0;
        }
        for (i = 0; i < 4 && clock_left > 0 && !paused; i++) {
            Fighter *p = &f[i];
            float ax = mx, az = 0;
            int jump = 0, a = 0, sp = 0, da = 0;
            if (i == 0) {
                jump = hit & PAD_TRIANGLE; a = hit & PAD_CROSS;
                sp = hit & PAD_CIRCLE; da = hit & PAD_SQUARE;
                guard[0] = (held & PAD_L1) && p->grounded;
                if (hit & PAD_R1) transform(i);
            } else {                                /* adversarios: perseguem o mais perto */
                float best = 1000, dx = 0, dz = 0, dy = 0;
                for (j = 0; j < 4; j++) {
                    float d = fabsf(f[j].x-p->x) + fabsf(f[j].y-p->y) + fabsf(f[j].z-p->z);
                    if (j != i && d < best) { best = d; dx = f[j].x-p->x; dy = f[j].y-p->y; dz = f[j].z-p->z; }
                }
                ax = fabsf(dx) > 1.0f ? (dx > 0 ? 0.5f : -0.5f) : 0;
                az = 0; (void)dz;
                a = best < 1.6f && rand() % (70 - 28*dif) == 0;
                guard[i] = dif && p->grounded && atk[0] > 0 && best < 2.2f && ((int)(t*2) + i) % (4 - dif) == 0;
                sp = p->evolution == EVOLUTION_THREE && best < 3 && rand() % 90 == 0;
                transform(i);
                for (j = 0; j < ORBS; j++) {      /* busca bolinhas proximas */
                    float d = fabsf(orb[j][0]-p->x) + fabsf(orb[j][1]-p->y);
                    if (orb_wait[j] <= 0 && p->energy < 100 && d < best*0.8f) {
                        best = d; ax = orb[j][0] > p->x ? 0.5f : -0.5f; dy = orb[j][1] - p->y - 1;
                    }
                }
                jump = (p->grounded && ((dy > 1.5f && rand() % 30 == 0) ||
                        !ground_at(p->x + ax*1.5f, p->z, p->y))) ||
                       (!p->grounded && p->velocity_y < -3 && !ground_at(p->x, p->z, p->y));
            }
            len = sqrtf(ax*ax + az*az);
            if (len > 1) { ax /= len; az /= len; len = 1; }
            if (guard[i]) { ax = 0; jump = a = sp = da = 0; }
            if (stun[i] > 0) stun[i] -= dt;
            else {
                if (ax != 0) yaw[i] = ax > 0 ? 2.1f : -2.1f;
                
                p->velocity_x = ax * 6.0f; p->velocity_z = az * 5.0f;
                if (jump && (p->grounded || p->jump_count < 2)) {
                    p->jump_count = p->grounded ? 1 : 2;
                    p->velocity_y = 12.0f;
                }
                if (a && atk[i] <= 0) { atk[i] = 1; strike(i, 1.8f, 10, 1); }
                if (sp && p->evolution == EVOLUTION_THREE && spc[i] <= 0) { spc[i] = 1.2f; strike(i, 3.5f, 25, 0); }
                if (da && dsh[i] <= 0) dsh[i] = 0.2f;
                if (dsh[i] > 0) {
                    p->velocity_x = sinf(yaw[i]) * 18.0f; p->velocity_z = 0;
                    dsh[i] -= dt;
                }
            }
            fighter_update(p, dt);
            for (j = 0; j < ORBS; j++)
                if (orb_wait[j] <= 0 && fabsf(orb[j][0]-p->x) < 0.8f && fabsf(orb[j][1]-p->y-0.9f) < 1.2f) {
                    p->energy = p->energy + 25 > 100 ? 100 : p->energy + 25;
                    orb_wait[j] = 6; burst(orb[j][0], orb[j][1]);
                }
            if (form[i] > 0 && (form[i] -= dt) <= 0) p->evolution = EVOLUTION_BASIC;
            if (p->y < -8.0f) { if (score[i] > 0) score[i]--; respawn(i); }
            if (atk[i] > 0) atk[i] -= dt * 3.5f;
            if (spc[i] > 0) spc[i] -= dt;
        }
        if (clock_left > 0 && !paused) clock_left -= dt;
        if (clock_left < 0) clock_left = 0;
        if (!paused) t += dt;
        cam_x += (f[0].x * 0.4f - cam_x) * 0.08f;

        for (j = 0; j < ORBS; j++) if (orb_wait[j] > 0 && !paused) orb_wait[j] -= dt;
        for (j = 0; j < DROPS && !paused && clock_left > 0; j++) if (drop[j].life > 0) {
            float old = drop[j].y;
            int k;
            drop[j].life -= dt;
            drop[j].vy -= 18.0f * dt;
            drop[j].x += drop[j].vx * dt;
            drop[j].y += drop[j].vy * dt;
            for (k = 0; k < 4; k++)                 /* pousa na plataforma */
                if (drop[j].vy < 0 && drop[j].x >= plats[k].x0 && drop[j].x <= plats[k].x1 &&
                    old >= plats[k].y + 0.4f && drop[j].y <= plats[k].y + 0.4f) {
                    drop[j].y = plats[k].y + 0.4f; drop[j].vy = 0; drop[j].vx = 0;
                }
            if (drop[j].y < -8.0f) drop[j].life = 0;
            for (i = 0; i < 4 && drop[j].life > 0 && drop[j].life < 7.6f; i++)
                if (f[i].energy < 100 && fabsf(drop[j].x-f[i].x) < 0.8f && fabsf(drop[j].y-f[i].y-0.9f) < 1.2f) {
                    f[i].energy = f[i].energy + 10 > 100 ? 100 : f[i].energy + 10;
                    drop[j].life = 0;
                }
        }

        gsKit_clear(gs, RGB(20,24,42));
        draw_map();
        for (i = 0; i < 4; i++) {
            shadow(&f[i]);
            org = v(f[i].x, f[i].y, f[i].z);
            yc = cosf(yaw[i]); ys = sinf(yaw[i]);
            team = RGB(cor[i][0],cor[i][1],cor[i][2]);
            for (ink = (i == 0); ink >= 0; ink--)
                draw_vampire(&f[i], fabsf(f[i].velocity_x) > 0.5f,
                             atk[i] > 0 ? sinf(atk[i] * 3.1416f) : 0);
            ink = 0;
        }
        gs->PrimAlphaEnable = GS_SETTING_ON;
        for (i = 0; i < 3; i++)                   /* raios de luz */
            gtri(v(-9+i*7,14,6), v(-13+i*7,-6,6), v(-9.5f+i*7,-6,6), GLOW(180,220,255,0x28), GLOW(180,220,255,0), GLOW(180,220,255,0));
        for (j = 0; j < ORBS; j++) if (orb_wait[j] <= 0) {
            float y = orb[j][1] + 0.18f*sinf(t*3 + j), p = 0.55f + 0.08f*sinf(t*8 + j);
            disc(orb[j][0], y, -0.3f, p, p, GLOW(40,150,255,0x80), GLOW(20,60,255,0));
            disc(orb[j][0], y, -0.4f, 0.22f, 0.22f, GLOW(255,255,255,0x80), GLOW(60,180,255,0x60));
        }
        for (i = 0; i < 4; i++) {
            org = v(f[i].x, f[i].y, f[i].z);
            if (f[i].evolution) draw_aura(&f[i]);
            if (atk[i] > 0) slash(&f[i], sinf(yaw[i]) > 0 ? 1 : -1, atk[i]);
            if (spc[i] > 0) bats(spc[i]);
            if (guard[i]) disc(f[i].x, f[i].y+1.2f, -0.8f, 1.2f, 1.6f, GLOW(120,200,255,0x10), GLOW(120,200,255,0x70));
        }
        for (j = 0; j < DROPS; j++) if (drop[j].life > 0) {
            disc(drop[j].x, drop[j].y, -0.5f, 0.4f, 0.4f, GLOW(40,150,255,0x80), GLOW(20,60,255,0));
            disc(drop[j].x, drop[j].y, -0.6f, 0.14f, 0.14f, GLOW(255,255,255,0x80), GLOW(60,180,255,0x60));
        }
        for (j = 0; j < 8; j++) if (fx[j].life > 0) {
            float k = 1 - fx[j].life/0.4f;
            int al = (int)(0x80*(1-k));
            disc(fx[j].x, fx[j].y, -0.8f, 0.4f+2*k, 0.4f+2*k, GLOW(255,240,180,al), GLOW(255,120,20,0));
            disc(fx[j].x, fx[j].y, -0.9f, 3*k, 0.15f, GLOW(255,255,255,al), GLOW(255,255,255,0));
            if (!paused) fx[j].life -= dt;
        }
        gs->PrimAlphaEnable = GS_SETTING_OFF;
        hud();
        if (paused) menu();
        gsKit_queue_exec(gs);
        gsKit_sync_flip(gs);
    }
    return 0;
}
