#include <kernel.h>
#include <sifrpc.h>
#include <loadfile.h>
#include <libpad.h>
#include <math.h>
#include <stdlib.h>
#include <malloc.h>
#include <gsKit.h>
#include <dmaKit.h>
#include "game.h"

#define RGB(r,g,b) GS_SETREG_RGBAQ(r,g,b,0x80,0)
typedef struct { float x, y, z; } V;
static int skin = -1;          /* textura da peca do personagem (-1 = lisa) */

static GSGLOBAL *gs;
static char pad_buffer[256] __attribute__((aligned(64)));
static struct padButtonStatus pad;
static float cam_x = 0.0f, t = 0.0f;
static float cam_h = 10.6f, cam_d = 34.0f;
/* transformacao do personagem: posicao e giro */
static u64 team;
static int ink; /* 1 = desenhando o contorno */
static u64 ghost;          /* != 0: desenha o personagem como brilho (rastro/clarao) */
static int rim_r = 40, rim_g = 60, rim_b = 110;   /* luz de recorte */
static V kpv; static float kang = 0.0f;           /* junta extra: joelho/cotovelo */
static float arm_pose = 0.0f; static int use_pose = 0;
static int lod = 0;        /* 1 = menos detalhe, ligado sozinho se o quadro pesar */
#define GLOW(r,g,b,a) GS_SETREG_RGBAQ(r,g,b,a,0)
static V org; static float yc = 1.0f, ys = 0.0f;

static V v(float x, float y, float z) { V p = {x, y, z}; return p; }
static float shk_x = 0.0f, shk_y = 0.0f;                       /* tremor da tela */
static float pl_c = 1.0f, pl_s = 0.0f, pl_h = 1.0f, pl_w = 1.0f;   /* inclinacao e amassa/estica */

/* camera: olha para +z, um pouco inclinada para baixo */
static int project(V p, float *sx, float *sy, int *sz)
{
    float rx = p.x - cam_x, ry = p.y - cam_h, rz = p.z + cam_d;
    float d = rz * 0.969f - ry * 0.247f;
    float up = ry * 0.969f + rz * 0.247f;
    if (d < 1.0f) return 0;
    *sx = gs->Width * 0.5f + rx * 680.0f / d + shk_x;
    *sy = gs->Height * 0.5f - up * 635.0f / d + shk_y;
    *sz = (int)(60000.0f / d);
    return *sx > -1400.0f && *sx < 2000.0f && *sy > -1400.0f && *sy < 1900.0f;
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

/* ---------- texturas geradas por codigo (64x64) ---------- */
#define TS 64
enum { TX_WOOD = 0, TX_DIRT, TX_ROCK, TX_ROOF, TX_FUR, TX_METAL, NTEX };
static GSTEXTURE tex[NTEX];
static float grade(int x, int y, int s)          /* ruido suave que repete sem emenda */
{
    int c = TS / s, x0 = x / c, y0 = y / c, x1 = (x0+1) % s, y1 = (y0+1) % s, k;
    float fx = (float)(x % c) / c, fy = (float)(y % c) / c, q[4];
    int px[4], py[4];
    px[0]=x0; py[0]=y0; px[1]=x1; py[1]=y0; px[2]=x0; py[2]=y1; px[3]=x1; py[3]=y1;
    for (k = 0; k < 4; k++) {
        u32 h = (u32)px[k]*374761393u + (u32)py[k]*668265263u + (u32)s*1442695041u;
        h = (h ^ (h >> 13)) * 1274126177u;
        q[k] = ((h >> 8) & 255) / 255.0f;
    }
    return (q[0]*(1-fx) + q[1]*fx)*(1-fy) + (q[2]*(1-fx) + q[3]*fx)*fy;
}
static void tex_init(void)
{
    int i, x, y;
    for (i = 0; i < NTEX; i++) {
        u32 *m;
        tex[i].Width = TS; tex[i].Height = TS; tex[i].PSM = GS_PSM_CT32;
        tex[i].Filter = GS_FILTER_LINEAR;
        tex[i].Mem = memalign(128, gsKit_texture_size(TS, TS, GS_PSM_CT32));
        tex[i].Vram = gsKit_vram_alloc(gs, gsKit_texture_size(TS, TS, GS_PSM_CT32), GSKIT_ALLOC_USERBUFFER);
        if (!tex[i].Mem || tex[i].Vram == GSKIT_ALLOC_ERROR) return;
        m = (u32 *)tex[i].Mem;
        for (y = 0; y < TS; y++)
            for (x = 0; x < TS; x++) {
                float n = grade(x, y, 8), fine = grade(x, y, 32), l;
                if (i == TX_WOOD) {             /* 4 tabuas em pe, com veios */
                    l = 128 + 30*sinf((x + 5*n)*1.4f) * grade(x, y, 4) + 28*(fine-0.5f) + 16*((x/16) % 2);
                    if (x % 16 == 0) l = 55;
                    if (x % 16 == 1) l += 40;
                    if (x % 16 == 8 && (y == 6 || y == 57)) l = 45;          /* pregos */
                } else if (i == TX_DIRT) {
                    l = 124 + 26*(n-0.5f) + 22*(fine-0.5f);
                    if (grade(x, y, 16) > 0.82f) l += 14;
                } else if (i == TX_ROCK) {      /* camadas de pedra */
                    l = 124 + 16*sinf((y + 9*n) * 0.589f) + 26*(fine-0.5f) + 26*(grade(x, y, 4)-0.5f);
                } else if (i == TX_FUR) {       /* pelos */
                    l = 200 + 70*(grade(x*4 % TS, y, 16)-0.5f) + 50*(fine-0.5f) + 30*(n-0.5f);
                } else if (i == TX_METAL) {     /* placas de metal */
                    l = 196 + 40*(n-0.5f) + (x + y < 40 ? 30 : 0);
                    if (y % 32 == 0 || x % 32 == 0) l = 105;
                    if ((x % 32 == 4 || x % 32 == 27) && (y % 32 == 4 || y % 32 == 27)) l = 250;
                } else {                        /* telhas e escamas */
                    int row = y / 10, col = (x + (row & 1)*5) % 11;
                    l = 92 + (y % 10)*7 + 30*(fine-0.5f);
                    if (col == 0 || y % 10 == 0) l = 56;
                }
                if (l < 0) l = 0;
                if (l > 255) l = 255;
                m[y*TS + x] = (u32)l | ((u32)l << 8) | ((u32)l << 16) | 0x80000000u;
            }
        gsKit_texture_upload(gs, &tex[i]);
    }
}
/* cor neutra da textura = 128 */
static void ttri(GSTEXTURE *tx, V a, float au, float av, u64 ca, V b, float bu, float bv, u64 cb,
                 V c, float cu, float cv, u64 cc)
{
    float x1, y1, x2, y2, x3, y3; int z1, z2, z3;
    if (project(a, &x1, &y1, &z1) && project(b, &x2, &y2, &z2) && project(c, &x3, &y3, &z3))
        gsKit_prim_triangle_goraud_texture_3d(gs, tx, x1, y1, z1, au, av, x2, y2, z2, bu, bv,
                                              x3, y3, z3, cu, cv, ca, cb, cc);
}
/* a,b em cima; c,d embaixo; su/sv = quantas unidades do mundo cabe uma textura */
/* ponto local do personagem -> mundo */
static V W(float x, float y, float z)
{
    /* Proporcao compacta estilo arena de luta PS2: corpo menor e cabeca
       um pouco maior. A escala parte do chao para nao afundar o lutador. */
    float head = y > 2.08f ? 1.16f : 1.0f;
    float sy = y > 2.08f ? (2.08f * 0.84f + (y - 2.08f) * 0.98f) : y * 0.84f;
    float scale = 0.84f * head;
    float lx = 0.85f*pl_w*scale*(x*yc + z*ys), dy = 0.85f*pl_h*sy - 1.3f;
    return v(org.x + lx*pl_c - dy*pl_s, org.y + 1.3f + lx*pl_s + dy*pl_c,
             org.z - 0.85f*pl_w*scale*(x*ys - z*yc));
}
static V WI(V p) { V q = W(p.x, p.y, p.z); if (ink) q.z += 0.3f; return q; }
static void ltri(V a, V b, V c, u64 col) { if (ink) return; tri(WI(a), WI(b), WI(c), ghost ? ghost : ink ? RGB(8,4,14) : col); }
static void lquad(V a, V b, V c, V d, u64 col) { ltri(a, b, c, col); ltri(a, c, d, col); }

/* gira em torno do pivo no eixo X (balanco de bracos e pernas) */
static V swing(V p, V pv, float a)
{
    static float la = 0.0f, lc = 1.0f, ls = 0.0f;
    float y = p.y - pv.y, z = p.z - pv.z;
    if (a != la) { la = a; lc = cosf(a); ls = sinf(a); }
    return v(p.x, pv.y + y * lc - z * ls, pv.z + y * ls + z * lc);
}

/* cor com luz pela normal local (nx,ny,nz): difusa + brilho + recorte */
static u64 lit(int r, int g, int b, float nx, float ny, float nz)
{
    float wx, wz, k, sp, rim, frio;
    if (ghost) return ghost;
    if (ink) return RGB(14,8,18);
    wx = nx*yc + nz*ys; wz = nz*yc - nx*ys;
    k = 0.74f - 0.36f*wx + 0.40f*ny - 0.42f*wz;              /* luz principal, degrade continuo */
    if (k < 0.36f) k = 0.36f;
    if (k > 1.3f) k = 1.3f;
    sp = k > 0.98f ? (k - 0.98f)*(k - 0.98f)*560.0f : 0.0f;  /* brilho */
    frio = k < 0.8f ? (0.8f - k)*48.0f : 0.0f;               /* sombra puxa para o azul */
    rim = wz > -0.45f ? (wz + 0.45f) * (0.6f + 0.4f*ny) : 0.0f;
    if (rim < 0) rim = 0;
    if (rim > 1) rim = 1;
    r = r*k + sp + rim_r*rim; g = g*k + sp + rim_g*rim + frio*0.3f; b = b*k + sp + rim_b*rim + frio;
    return RGB(r > 255 ? 255 : r, g > 255 ? 255 : g, b > 255 ? 255 : b);
}
/* senos prontos: evita milhares de sinf/cosf por quadro */

static V rot(float x, float y, float z, V pv, float c, float s)
{
    if (kang != 0.0f) { V q = swing(v(x, y, z), kpv, kang); x = q.x; y = q.y; z = q.z; }
    y -= pv.y; z -= pv.z;
    return v(x, pv.y + y*c - z*s, pv.z + y*s + z*c);
}
typedef struct { float x, y, u, v; int z, ok; u64 c; } P;       /* vertice ja na tela */
static P ponto(V local, u64 c)
{
    P p;
    p.ok = project(WI(local), &p.x, &p.y, &p.z);
    p.c = c; p.u = p.v = 0;
    return p;
}
#ifndef LADO_FRENTE
#define LADO_FRENTE -1.0f
#endif
static void face(const P *a, const P *b, const P *c)
{
    if (!a->ok || !b->ok || !c->ok) return;
    {   /* faces escondidas nao vao para o chip grafico; no contorno e o contrario */
        float area = (b->x - a->x)*(c->y - a->y) - (c->x - a->x)*(b->y - a->y);
        if (ink ? area*LADO_FRENTE > 0 : area*LADO_FRENTE < 0) return;
    }
    if (skin >= 0 && !ghost && !ink) {
        u64 k[3]; int i; const P *q[3];
        q[0] = a; q[1] = b; q[2] = c;
        for (i = 0; i < 3; i++) {       /* na textura, 128 = cor neutra */
            int r = (q[i]->c & 255)*5/8, g = ((q[i]->c >> 8) & 255)*5/8, bl = ((q[i]->c >> 16) & 255)*5/8;
            k[i] = RGB(r, g, bl);
        }
        gsKit_prim_triangle_goraud_texture_3d(gs, &tex[skin], a->x,a->y,a->z,a->u,a->v, b->x,b->y,b->z,b->u,b->v,
                                              c->x,c->y,c->z,c->u,c->v, k[0],k[1],k[2]);
        return;
    }
    if (ghost || ink)
        gsKit_prim_triangle_3d(gs, a->x,a->y,a->z, b->x,b->y,b->z, c->x,c->y,c->z, a->c);
    else
        gsKit_prim_triangle_gouraud_3d(gs, a->x,a->y,a->z, b->x,b->y,b->z, c->x,c->y,c->z, a->c,b->c,c->c);
}
/* membro arredondado de 6 lados */
static void block(float x, float z, float y0, float y1, float w0, float d0,
                  float w1, float d1, V pv, float a, int r, int g, int b)
{
    static const float C[6] = {1, 0.5f, -0.5f, -1, -0.5f, 0.5f};
    static const float S[6] = {0, 0.866f, 0.866f, 0, -0.866f, -0.866f};
    float e = ink ? 0.065f : 0.0f, c = cosf(a), sn = sinf(a);
    P hi[6], lo[6], top;
    int i;
    top = ponto(rot(x, y1+e, z, pv, c, sn), lit(r,g,b,0,1,0));
    for (i = 0; i < 6; i++) {
        u64 k = lit(r,g,b,C[i],0,S[i]);
        hi[i] = ponto(rot(x+(w1*1.15f+e)*C[i], y1+e, z+(d1*1.15f+e)*S[i], pv, c, sn), k);
        lo[i] = ponto(rot(x+(w0*1.15f+e)*C[i], y0-e, z+(d0*1.15f+e)*S[i], pv, c, sn), k);
    }
    for (i = 0; i < 6; i++) {
        int n = (i+1) % 6;
        P ha = hi[i], hb = hi[n], la = lo[i], lb = lo[n], ta = hi[i], tb = hi[n];
        ha.u = la.u = i*24.0f; hb.u = lb.u = (i+1)*24.0f; ha.v = hb.v = 0; la.v = lb.v = 48;
        face(&ha, &lb, &hb);
        face(&ha, &la, &lb);
        ta.c = tb.c = top.c;
        if (!ink) face(&top, &ta, &tb);     /* a tampa nao aparece no contorno */
    }
}
#define BU 12
#define BV 6
static float bc[BU+1], bs[BU+1], vc[BV+1], vs[BV+1];
static void tables(void)
{
    int i;
    for (i = 0; i <= BU; i++) { bc[i] = cosf(i*6.2832f/BU); bs[i] = sinf(i*6.2832f/BU); }
    for (i = 0; i <= BV; i++) { vc[i] = cosf(-1.5708f + i*3.1416f/BV); vs[i] = sinf(-1.5708f + i*3.1416f/BV); }
}
static void ball(float x, float y, float z, float rx, float ry, float rz,
                 V pv, float a, int r, int g, int b)
{
    P m[BV+1][BU];
    int i, j;
    int d = (rx < 0.3f || lod || ink || ghost) ? 3 : rx >= 0.44f ? 1 : 2;   /* cabeca e peito: mais redondos */
    float c = cosf(a), sn = sinf(a);
    if (ink && rx < 0.2f) return;            /* pecas pequenas: sem contorno */
    if (ink) { rx += 0.065f; ry += 0.065f; rz += 0.065f; }
    for (j = 0; j <= BV; j += d)
        for (i = 0; i < BU; i += d) {
            float nx = vc[j]*bc[i], ny = vs[j], nz = vc[j]*bs[i];
            m[j][i] = ponto(rot(x + rx*nx, y + ry*ny, z + rz*nz, pv, c, sn), lit(r,g,b,nx,ny,nz));
        }
    for (j = 0; j < BV; j += d)
        for (i = 0; i < BU; i += d) {
            int n = (i+d) % BU;
            P a0 = m[j][i], a1 = m[j][n], b1 = m[j+d][n], b0 = m[j+d][i];
            a0.u = b0.u = i*12.0f; a1.u = b1.u = (i+d)*12.0f; a0.v = a1.v = j*11.0f; b0.v = b1.v = (j+d)*11.0f;
            face(&a0, &a1, &b1);
            face(&a0, &b1, &b0);
        }
}

/* ---------- MAPA: ilhas de pedra na cachoeira ---------- */
typedef struct { float x0, x1, y, z0, z1; } Plat;
static int mapa = 0;                 /* 0 = faroeste, 1 = cachoeira, 2 = tempestade */
#define NPLAT 6
#define VAZIO {1.0f, 0.0f, -100.0f, 0.0f, 0.0f}
static const Plat mapas[3][NPLAT] = {
    {{-20.0f,20.0f, 0.0f, -2.5f, 2.5f},     /* 1o andar: rua inteira, sem buracos */
     {-18.0f,-13.4f,3.4f, -1.4f, 1.6f},     /* 2o andar: cinco passarelas */
     {-10.4f,-5.0f, 3.4f, -1.4f, 1.6f},
     {-2.8f,  2.8f, 3.4f, -1.4f, 1.6f},
     { 5.0f, 10.4f, 3.4f, -1.4f, 1.6f},
     {13.4f, 18.0f, 3.4f, -1.4f, 1.6f}},
    {{-8.0f, -0.6f, 0.0f, -2.5f, 2.5f},
     { 1.4f,  8.0f, 0.0f, -2.2f, 2.5f},
     { 0.2f,  5.8f, 3.8f, -1.5f, 1.8f},
     {-7.6f, -3.6f, 3.0f, -1.3f, 1.3f}, VAZIO, VAZIO},
    {{-5.2f,  5.2f, 0.0f, -2.2f, 2.2f},
     {-11.0f,-5.8f, 2.0f, -1.6f, 1.8f},
     { 5.8f, 11.0f, 2.0f, -1.6f, 1.8f},
     {-2.4f,  2.4f, 4.2f, -1.2f, 1.4f}, VAZIO, VAZIO},
};
static Plat plats[NPLAT];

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

static void disc(float x, float y, float z, float rx, float ry, u64 in, u64 out);
static void draw_waterfall(void)
{
    int i, k;
    gquad(v(-44,24,10), v(44,24,10), v(44,-18,10), v(-44,-18,10), RGB(90,110,135), RGB(20,24,42));
    for (i = -12; i < 46; i++) {                          /* quedas d'agua */
        float x = -17 + i;
        if (i == 6 || i == 7 || i == 24 || i == 25) continue;        /* frestas de rocha */
        gquad(v(x,24,9.8f), v(x+1.02f,24,9.8f), v(x+1.02f,-18,9.8f), v(x,-18,9.8f),
              (i&1) ? RGB(150,215,240) : RGB(190,235,250), (i&1) ? RGB(30,80,130) : RGB(50,110,160));
        for (k = 0; k < 2; k++) {                         /* espuma caindo */
            float y = 16 - fmodf(t*9 + k*14 + (i+12)*3.7f, 28);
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

static void tq(int id, V a, V b, V c, V d, float u, float h, u64 top, u64 bot)
{
    float U = u * TS, H = h * TS;
    ttri(&tex[id], a,0,0,top, b,U,0,top, c,U,H,bot);
    ttri(&tex[id], a,0,0,top, c,U,H,bot, d,0,H,bot);
}
static void wall(int id, float x0, float y0, float x1, float y1, float z, float esc, u64 top, u64 bot)
{
    tq(id, v(x0,y1,z), v(x1,y1,z), v(x1,y0,z), v(x0,y0,z), (x1-x0)/esc, (y1-y0)/esc, top, bot);
}

/* ---------- MAPA: vila do faroeste (chao plano, sem buracos) ---------- */
#define LADO 20.0f
/* letras 3x5 (A-Z), uma linha por digito octal */
static const unsigned short letras[26] = {
    025755,065656,034443,065556,074647,074644,034553,055755,072227,011152,055655,044447,057755,
    065555,025552,065644,025573,065655,034216,072222,055557,055552,055775,055255,055222,071247};
static void placa(float cx, float y, float z, const char *s, float p)
{
    int i, n = 0;
    float x, w;
    while (s[n]) n++;
    w = n*4*p - p; x = cx - w/2;
    wall(TX_WOOD, x-3*p, y-p*2.0f, x+w+3*p, y+p*7.0f, z, 2.0f, RGB(92,58,34), RGB(60,36,22));
    wall(TX_WOOD, x-2*p, y-p, x+w+2*p, y+p*6, z-0.06f, 3.0f, RGB(196,168,118), RGB(166,136,92));
    for (; *s; s++, x += 4*p)
        for (i = 0; i < 15; i++)
            if (letras[*s - 'A'] & (1 << (14 - i)))
                rect(x+(i%3)*p, y+(4-i/3)*p, x+(i%3+1)*p, y+(5-i/3)*p, z-0.12f, RGB(62,20,10));
}
static void janela(float x, float y, float z)
{
    wall(TX_WOOD, x-0.62f, y-0.72f, x+0.62f, y+0.72f, z, 1.6f, RGB(150,122,92), RGB(96,74,54));
    gquad(v(x-0.45f,y+0.55f,z-0.06f), v(x+0.45f,y+0.55f,z-0.06f), v(x+0.45f,y-0.55f,z-0.06f), v(x-0.45f,y-0.55f,z-0.06f),
          RGB(70,82,120), RGB(226,150,72));
    tri(v(x-0.4f,y+0.5f,z-0.08f), v(x-0.1f,y+0.5f,z-0.08f), v(x-0.4f,y+0.05f,z-0.08f), RGB(160,170,200));
    rect(x-0.035f, y-0.55f, x+0.035f, y+0.55f, z-0.1f, RGB(62,40,26));
    rect(x-0.45f, y-0.035f, x+0.45f, y+0.035f, z-0.1f, RGB(62,40,26));
    wall(TX_WOOD, x-0.72f, y-0.86f, x+0.72f, y-0.7f, z-0.14f, 1.0f, RGB(178,142,102), RGB(110,82,56));
}
static void casa(float x0, float x1, float h, float z, int r, int g, int b, const char *nome)
{
    float cx = (x0+x1)/2, x;
    u64 hi = RGB(r,g,b), lo = RGB(r*2/3, g*2/3, b*2/3), lado = RGB(r/2, g/2, b/2);
    int s, k;
    if (fabsf(cx - cam_x) > 0.55f*(cam_d + z) + (x1-x0)) return;    /* fora da tela: nao desenha */
    wall(TX_WOOD, x0, 0, x1, h, z, 2.2f, hi, lo);
    /* laterais: dao volume */
    tq(TX_WOOD, v(x0,h,z+3), v(x0,h,z), v(x0,0,z), v(x0,0,z+3), 1.4f, h/2.2f, lado, lado);
    tq(TX_WOOD, v(x1,h,z), v(x1,h,z+3), v(x1,0,z+3), v(x1,0,z), 1.4f, h/2.2f, lado, lado);
    /* fachada alta com cornija */
    wall(TX_WOOD, cx-1.6f, h, cx+1.6f, h+0.85f, z, 2.2f, hi, hi);
    wall(TX_WOOD, x0-0.2f, h-0.06f, x1+0.2f, h+0.22f, z-0.15f, 1.0f, RGB(160,124,90), RGB(92,66,46));
    wall(TX_WOOD, cx-1.8f, h+0.8f, cx+1.8f, h+1.05f, z-0.1f, 1.0f, RGB(160,124,90), RGB(92,66,46));
    for (s = 0; s < 2; s++) {
        float px = s ? x1-0.22f : x0;
        wall(TX_WOOD, px, 0, px+0.22f, h, z-0.1f, 1.2f, RGB(150,118,88), RGB(90,66,46));
    }
    placa(cx, h-1.05f, z-0.2f, nome, 0.13f);
    for (x = x0+1.0f, k = 0; k < 2; x = x1-1.0f, k++) { janela(x, 3.45f, z-0.1f); janela(x, 1.15f, z-0.1f); }
    /* porta */
    wall(TX_WOOD, cx-0.72f, 0, cx+0.72f, 2.05f, z-0.1f, 1.5f, RGB(96,72,52), RGB(64,46,34));
    rect(cx-0.58f, 0, cx+0.58f, 1.9f, z-0.14f, RGB(38,20,18));
    wall(TX_WOOD, cx-0.58f, 0.5f, cx-0.04f, 1.45f, z-0.2f, 0.9f, RGB(186,130,76), RGB(130,84,48));
    wall(TX_WOOD, cx+0.04f, 0.5f, cx+0.58f, 1.45f, z-0.2f, 0.9f, RGB(186,130,76), RGB(130,84,48));
    /* sombra e telhado da varanda, com colunas */
    wall(TX_WOOD, x0, 1.75f, x1, 2.05f, z-0.12f, 2.0f, RGB(58,38,34), RGB(86,60,48));
    tq(TX_ROOF, v(x0,2.5f,z-0.15f), v(x1,2.5f,z-0.15f), v(x1+0.25f,2.0f,z-1.25f), v(x0-0.25f,2.0f,z-1.25f),
       (x1-x0)/2.2f, 0.75f, RGB(170,120,104), RGB(128,86,78));
    rect(x0-0.25f, 1.9f, x1+0.25f, 2.0f, z-1.27f, RGB(72,46,32));
    for (s = 0; s < 2; s++) {
        float px = s ? x1-0.15f : x0+0.01f;
        wall(TX_WOOD, px, 0, px+0.14f, 2.0f, z-1.22f, 1.0f, RGB(160,122,86), RGB(96,68,44));
    }
}
static void cacto(float x, float z, float h)
{
    u64 c = RGB(78,142,78), d = RGB(30,76,48);
    int s;
    for (s = -1; s <= 1; s += 2) {
        gquad(v(x,h,z), v(x+s*0.24f,h-0.12f,z), v(x+s*0.24f,0,z), v(x,0,z), c, d);
        float y = h*(s < 0 ? 0.4f : 0.55f);
        rect(x + (s < 0 ? -0.8f : 0.2f), y, x + (s < 0 ? -0.2f : 0.8f), y+0.3f, z+0.02f, d);
        gquad(v(x+s*0.8f-0.17f,y+1.0f,z), v(x+s*0.8f+0.17f,y+1.0f,z), v(x+s*0.8f+0.17f,y,z), v(x+s*0.8f-0.17f,y,z), c, d);
    }
    rect(x-0.02f, 0, x+0.02f, h-0.1f, z-0.03f, d);
}
static void barril(float x, float y, float z)
{
    int i;
    static const float px[5] = {-0.34f,-0.26f,0,0.26f,0.34f}, pz[5] = {0,-0.22f,-0.3f,-0.22f,0};
    static const int l[4] = {86,128,148,108};
    for (i = 0; i < 4; i++)
        tq(TX_WOOD, v(x+px[i],y+0.9f,z+pz[i]), v(x+px[i+1],y+0.9f,z+pz[i+1]),
           v(x+px[i+1],y,z+pz[i+1]), v(x+px[i],y,z+pz[i]), 0.25f, 0.8f,
           RGB(l[i]+20,l[i]*3/4,l[i]/2), RGB(l[i]*2/3,l[i]/2,l[i]/3));
    rect(x-0.3f, y+0.18f, x+0.3f, y+0.26f, z-0.34f, RGB(62,58,66));
    rect(x-0.3f, y+0.64f, x+0.3f, y+0.72f, z-0.34f, RGB(62,58,66));
}
/* montanha de topo irregular */
static void serra(float cx, float w, float h, float z, u64 top, u64 bot)
{
    static const float px[7] = {-1.0f,-0.62f,-0.45f,-0.1f,0.25f,0.55f,1.0f};
    static const float py[7] = { 0.05f, 0.72f, 0.95f, 0.88f,1.0f, 0.68f,0.08f};
    int i;
    for (i = 0; i < 6; i++) {
        V a = v(cx+w*px[i], h*py[i], z), b = v(cx+w*px[i+1], h*py[i+1], z);
        tq(TX_ROCK, a, b, v(b.x,-1,z), v(a.x,-1,z), w*(px[i+1]-px[i])/5.0f, h/5.0f, top, bot);
        gquad(a, b, v(b.x,b.y-0.18f,z-0.05f), v(a.x,a.y-0.18f,z-0.05f), RGB(255,190,140), top == bot ? top : RGB(196,120,104));
    }
}
static void passarela(const Plat *p)
{
    float x, w = p->x1 - p->x0;
    int i;
    tq(TX_WOOD, v(p->x0,p->y,p->z1), v(p->x1,p->y,p->z1), v(p->x1,p->y,p->z0), v(p->x0,p->y,p->z0),
       w/1.8f, 1.0f, RGB(170,128,86), RGB(206,156,102));
    wall(TX_WOOD, p->x0, p->y-0.38f, p->x1, p->y, p->z0, 1.4f, RGB(176,124,78), RGB(86,54,34));
    rect(p->x0, p->y-0.05f, p->x1, p->y, p->z0-0.03f, RGB(236,190,130));
    for (i = 0; i < 2; i++) {                               /* pilares e escoras atras */
        float px = i ? p->x1-0.4f : p->x0+0.15f, s = i ? -1.0f : 1.0f;
        wall(TX_WOOD, px, 0, px+0.25f, p->y-0.3f, p->z1, 1.2f, RGB(132,94,62), RGB(82,56,38));
        quad(v(px+0.12f,p->y-1.3f,p->z1), v(px+0.12f+s,p->y-0.35f,p->z1),
             v(px+0.12f+s*0.75f,p->y-0.35f,p->z1), v(px+0.12f,p->y-1.05f,p->z1), RGB(104,70,44));
    }
    for (x = p->x0+0.1f; x < p->x1; x += 0.85f)             /* corrimao atras */
        rect(x, p->y, x+0.09f, p->y+0.8f, p->z1, RGB(126,84,50));
    wall(TX_WOOD, p->x0, p->y+0.75f, p->x1, p->y+0.93f, p->z1-0.05f, 1.5f, RGB(174,126,80), RGB(120,82,52));
}
static void beam(float x0, float y0, float x1, float y1, float z, float w, u64 c0, u64 c1);
static void ring(float x, float y, float z, float rx, float ry, float w, u64 in, u64 out);
static void draw_west(void)
{
    int i, j;
    float x, p;
    /* ceu */
    gquad(v(-72,32,24), v(72,32,24), v(72,13,24), v(-72,13,24), RGB(44,52,112), RGB(118,96,160));
    gquad(v(-72,13,24), v(72,13,24), v(72,6,24), v(-72,6,24), RGB(118,96,160), RGB(236,130,112));
    gquad(v(-72,6,24), v(72,6,24), v(72,-4,24), v(-72,-4,24), RGB(236,130,112), RGB(255,204,116));
    /* serras em tres distancias (mais longe = mais clara) */
    serra(-19, 10, 11.5f, 21.0f, RGB(122,84,124), RGB(166,110,120));
    serra( 17, 12, 12.5f, 21.2f, RGB(122,84,124), RGB(166,110,120));
    serra(  1,  8,  6.0f, 20.0f, RGB(142,90,112), RGB(184,120,106));
    serra(-24,  9, 10.0f, 16.0f, RGB(130,70,62), RGB(92,52,54));
    serra( 25, 10, 11.0f, 16.0f, RGB(130,70,62), RGB(92,52,54));
    serra(-10,  7,  3.6f, 15.0f, RGB(146,80,62), RGB(108,62,52));
    serra(-42, 11, 11.0f, 18.0f, RGB(130,70,62), RGB(92,52,54));
    serra( 43, 11, 10.0f, 18.0f, RGB(130,70,62), RGB(92,52,54));
    /* chao plano, em ladrilhos pequenos (menos distorcao de perto) */
    for (j = 0; j < 13; j++) {
        static const float zz[14] = {-35,-26,-19,-15,-11.5f,-8.5f,-6,-4,-2,0,2.5f,5.5f,9,15};
        float z0 = zz[j], z1 = zz[j+1], meia = (z1 + cam_d)*0.56f + 4.0f;
        u64 a = j >= 11 ? RGB(186,122,88) : RGB(186,132,84), b = j < 4 ? RGB(128,86,56) : RGB(190,136,88);
        if (z0 < 7.0f - cam_d) z0 = 7.0f - cam_d;
        if (z0 >= z1) continue;
        for (x = -54; x < 54; x += 6.0f)          /* ladrilhos grandes: menos triangulos */
            if (x + 6 > cam_x - meia && x < cam_x + meia)
                tq(TX_DIRT, v(x,-0.02f,z1), v(x+6,-0.02f,z1), v(x+6,-0.02f,z0), v(x,-0.02f,z0), 2.0f, (z1-z0)/3.0f, a, b);
    }
    /* marcas de rodas */
    for (i = 0; i < 2; i++) {
        float z = i ? -5.6f : -3.6f;
        if (z < 7.0f - cam_d) continue;
        for (x = -42; x < 42; x += 6.0f)
            quad(v(x,0.0f,z+0.22f), v(x+6,0.0f,z+0.22f), v(x+6,0.0f,z-0.1f), v(x,0.0f,z-0.1f), RGB(118,76,48));
    }
    /* predios */
    casa(-30.0f,-24.4f, 5.6f, 6.2f, 176,132, 78, "FERREIRO");
    casa(-23.0f,-17.6f, 6.4f, 6.6f, 112,140, 96, "CORREIO");
    casa( 15.2f, 20.6f, 6.6f, 6.6f, 186,110, 62, "ARMAZEM");
    casa( 22.0f, 27.6f, 5.2f, 6.0f, 100,126,160, "MERCADO");
    casa(-16.2f,-11.6f, 4.9f, 7.0f, 140,128,100, "LOJA");
    casa(-10.6f, -5.6f, 5.9f, 5.6f,  78,140,142, "BANCO");
    casa( -4.4f,  1.2f, 6.6f, 6.4f, 190, 78, 60, "SALOON");
    casa(  2.6f,  7.4f, 5.4f, 5.8f, 204,162, 90, "HOTEL");
    casa(  8.6f, 13.6f, 6.0f, 5.4f, 134,108,150, "XERIFE");
    /* caixa d'agua */
    wall(TX_WOOD, -34.40f,0,-34.10f,6.5f, 8, 1, RGB(120,84,54), RGB(80,54,36));
    wall(TX_WOOD, -32.00f,0,-31.70f,6.5f, 8, 1, RGB(120,84,54), RGB(80,54,36));
    wall(TX_WOOD, -35.00f,6.2f,-31.10f,9.2f, 7.9f, 1.8f, RGB(178,122,74), RGB(100,66,42));
    rect(-35.00f,6.8f,-31.10f,6.95f, 7.8f, RGB(62,54,58)); rect(-35.00f,8.3f,-31.10f,8.45f, 7.8f, RGB(62,54,58));
    tri(v(-35.30f,9.2f,7.9f), v(-33.05f,10.8f,7.9f), v(-30.80f,9.2f,7.9f), RGB(112,48,40));
    /* moinho de vento girando */
    beam(31.2f,0, 32.4f,8.2f, 8.0f, 0.16f, RGB(92,62,44), RGB(92,62,44));
    beam(33.6f,0, 32.4f,8.2f, 8.0f, 0.16f, RGB(92,62,44), RGB(92,62,44));
    for (i = 0; i < 8; i++) {
        float a = t*1.4f + i*0.785f;
        tri(v(32.4f,8.2f,7.8f), v(32.4f+2.1f*cosf(a), 8.2f+2.1f*sinf(a), 7.8f),
            v(32.4f+2.1f*cosf(a+0.35f), 8.2f+2.1f*sinf(a+0.35f), 7.8f), (i&1) ? RGB(208,188,170) : RGB(160,140,132));
    }
    /* cercas e caixotes nas duas pontas: paredes da arena */
    for (i = -1; i <= 1; i += 2) {
        float e = i*(LADO+0.55f);
        for (j = 0; j < 4; j++) {
            float z = -2.4f + j*1.5f;
            wall(TX_WOOD, e-0.14f, 0, e+0.14f, 1.7f, z, 1.0f, RGB(170,126,84), RGB(96,66,44));
        }
        tq(TX_WOOD, v(e,1.45f,2.1f), v(e,1.45f,-2.4f), v(e,1.15f,-2.4f), v(e,1.15f,2.1f), 2, 0.2f, RGB(160,116,76), RGB(130,92,60));
        barril(e + i*1.1f, 0, -1.2f); barril(e + i*1.9f, 0, -0.4f);
        wall(TX_WOOD, e+i*0.6f-0.55f, 0, e+i*0.6f+0.55f, 1.1f, 1.6f, 1.1f, RGB(188,142,92), RGB(116,82,52));
    }
    cacto(23.4f, 2.0f, 3.0f); cacto(-23.0f, 1.6f, 2.4f); cacto(30.0f, 9.0f, 4.2f); cacto(-31.0f, 6.0f, 3.4f);
    barril(-6.2f, 0, 4.0f); barril(1.8f, 0, 4.4f); barril(2.5f, 0, 4.6f); barril(8.0f, 0, 3.9f);
    for (i = 1; i < NPLAT; i++) passarela(&plats[i]);
    /* bola de feno rolando ao fundo */
    p = -32 + fmodf(t*3.2f, 64.0f);
    for (i = 0; i < 11; i++) {
        float a = i*0.57f - t*6, hop = fabsf(sinf(t*4))*0.5f + 0.6f;
        beam(p+0.55f*cosf(a), hop+0.55f*sinf(a), p+0.45f*cosf(a+2.4f), hop+0.45f*sinf(a+2.4f), 3.1f, 0.05f,
             RGB(196,150,80), RGB(128,90,44));
    }
    /* passaros */
    for (i = 0; i < 5; i++) {
        float bx = -26 + fmodf(t*(1.6f+i*0.12f) + i*2.3f, 52.0f), by = 10.5f + (i%3)*0.8f + sinf(t+i)*0.3f;
        float a = sinf(t*7 + i*1.9f)*0.25f;
        tri(v(bx,by,19), v(bx-0.7f,by+a,19), v(bx-0.15f,by-0.14f,19), RGB(58,34,60));
        tri(v(bx,by,19), v(bx+0.7f,by+a,19), v(bx+0.15f,by-0.14f,19), RGB(58,34,60));
    }

    /* ---- efeitos de luz ---- */
    gs->PrimAlphaEnable = GS_SETTING_ON;
    disc(-7, 8.0f, 23.0f, 6.0f, 6.0f, GLOW(255,170,90,0x58), GLOW(255,120,60,0));          /* sol */
    disc(-7, 8.0f, 22.9f, 1.7f, 1.7f, GLOW(255,240,190,0x80), GLOW(255,200,110,0x70));
    for (i = 0; i < 7; i++) {                                                             /* nuvens */
        float cx = -34 + fmodf(i*10.5f + t*0.45f, 68.0f), cy = 9.0f + (i%4)*1.5f;
        for (j = 0; j < 3; j++)
            disc(cx + j*1.9f, cy + (j==1)*0.35f, 22.5f - i*0.03f - j*0.01f, 3.4f - j*0.3f, 0.6f,
                 GLOW(255,150,130,0x30), GLOW(200,90,140,0));
    }
    gquad(v(-48,3.5f,14.0f), v(48,3.5f,14.0f), v(48,0,14.0f), v(-48,0,14.0f), GLOW(255,170,120,0), GLOW(255,170,120,0x38));
    for (i = -1; i <= 1; i += 2)                                                          /* fumaca das chamines */
        for (j = 0; j < 6; j++) {
            p = fmodf(t*0.22f + j/6.0f, 1.0f);
            disc(i*8.0f - 0.8f + p*2.6f + sinf(p*9+j)*0.25f, 6.6f + p*4.5f, 9.0f - j*0.02f, 0.3f+p*1.1f, 0.3f+p*0.9f,
                 GLOW(190,160,170,(int)(0x34*(1-p))), GLOW(120,90,120,0));
        }
    for (i = 0; i < 4; i++) {                                                             /* lampioes */
        static const float lx[4] = {-9.2f,-2.9f,4.0f,10.0f}, lz[4] = {4.3f,5.1f,4.5f,4.1f};
        float f1 = 0.9f + 0.1f*sinf(t*11 + i*3);
        disc(lx[i], 1.55f, lz[i], 1.0f*f1, 1.0f*f1, GLOW(255,170,60,0x48), GLOW(255,100,20,0));
        disc(lx[i], 1.55f, lz[i]-0.05f, 0.14f, 0.2f, GLOW(255,250,200,0x80), GLOW(255,190,80,0x60));
    }
    for (i = 0; i < 22; i++) {                                                            /* poeira no vento */
        p = -24 + fmodf(t*(1.2f + (i%5)*0.3f) + i*4.7f, 48.0f);
        disc(p, 0.3f + (i%7)*0.45f + sinf(t*1.7f+i)*0.3f, 3.0f + (i%3)*0.5f, 0.09f, 0.07f,
             GLOW(255,214,160,0x50), GLOW(255,190,130,0));
    }
    gs->PrimAlphaEnable = GS_SETTING_OFF;
}
/* ---------- MAPA: pilares na tempestade ---------- */
static void bolt(float x, float y, float len, float z, int seed, u64 c);
static void pilar(const Plat *p, float fundo)
{
    float w = p->x1 - p->x0, cx = (p->x0+p->x1)*0.5f, y = p->y;
    float m0 = cx - w*0.27f, m1 = cx + w*0.27f, meio = y - fundo*0.45f, base = y - fundo;
    int i;
    /* rocha: larga em cima, afinando para baixo */
    tq(TX_ROCK, v(p->x0+0.25f,y-0.5f,p->z0+0.3f), v(p->x1-0.25f,y-0.5f,p->z0+0.3f), v(m1,meio,p->z0+0.6f), v(m0,meio,p->z0+0.6f),
       w/3.0f, fundo*0.45f/3.0f, RGB(170,86,74), RGB(112,52,58));
    tq(TX_ROCK, v(m0,meio,p->z0+0.6f), v(m1,meio,p->z0+0.6f), v(cx+w*0.34f,base,p->z0+0.6f), v(cx-w*0.34f,base,p->z0+0.6f),
       w/4.0f, fundo*0.55f/3.0f, RGB(112,52,58), RGB(40,22,38));
    for (i = -1; i <= 1; i++) {                               /* fendas escuras */
        float x = cx + i*w*0.24f;
        tri(v(x-0.22f,y-0.5f,p->z0+0.2f), v(x+0.22f,y-0.5f,p->z0+0.2f), v(x-i*0.4f,meio-(i?0:0.8f),p->z0+0.4f), RGB(52,24,36));
    }
    /* laje de pedra em cima */
    tq(TX_ROCK, v(p->x0,y,p->z1), v(p->x1,y,p->z1), v(p->x1,y,p->z0), v(p->x0,y,p->z0), w/2.0f, 1.0f,
       RGB(96,112,110), RGB(138,156,148));
    wall(TX_ROCK, p->x0, y-0.55f, p->x1, y, p->z0, 1.6f, RGB(116,130,126), RGB(56,62,72));
    rect(p->x0, y-0.07f, p->x1, y, p->z0-0.03f, RGB(196,214,196));
    rect(p->x0, y-0.62f, p->x1, y-0.53f, p->z0-0.03f, RGB(22,14,26));
    for (i = 1; i < (int)(w/1.3f); i++)                       /* juntas da pedra */
        rect(p->x0+i*1.3f, y-0.46f, p->x0+i*1.3f+0.08f, y-0.12f, p->z0-0.03f, RGB(36,38,50));
}
static void draw_storm(void)
{
    int i, j, raio = fmodf(t, 4.3f) < 0.18f;
    u64 topo = raio ? RGB(84,76,112) : RGB(24,20,38);
    gquad(v(-56,34,24), v(56,34,24), v(56,9,24), v(-56,9,24), topo, RGB(72,42,70));
    gquad(v(-56,9,24), v(56,9,24), v(56,1,24), v(-56,1,24), RGB(72,42,70), RGB(146,66,76));
    gquad(v(-56,1,24), v(56,1,24), v(56,-20,24), v(-56,-20,24), RGB(146,66,76), RGB(30,14,32));
    /* rochedos ao longe */
    serra(-23, 9, 5.5f, 21.0f, RGB(112,100,118), RGB(70,52,78));
    serra( 21, 8, 7.0f, 21.2f, RGB(112,100,118), RGB(70,52,78));
    serra( -6, 5, 1.8f, 20.0f, RGB(84,66,92), RGB(52,36,62));
    serra(  9, 4, 2.6f, 19.0f, RGB(84,66,92), RGB(52,36,62));
    gs->PrimAlphaEnable = GS_SETTING_ON;
    for (i = 0; i < 10; i++) {                                /* nuvens pesadas */
        float cx = -38 + fmodf(i*8.3f + t*(0.5f + (i%3)*0.2f), 76.0f), cy = 7.5f + (i%5)*1.9f;
        for (j = 0; j < 3; j++)
            disc(cx + j*2.4f, cy + (j==1)*0.5f, 18.5f - i*0.03f - j*0.01f, 4.6f - j*0.4f, 0.75f,
                 GLOW(150,50,80,0x30), GLOW(90,30,70,0));
    }
    if (raio) {
        float x = -14 + ((int)(t/4.3f)*11) % 28;
        bolt(x, 4.0f, 11.0f, 17.0f, (int)(t/4.3f), GLOW(220,225,255,0x80));
        disc(x, 10.0f, 17.5f, 7.0f, 7.0f, GLOW(150,150,255,0x40), GLOW(80,60,200,0));
    }
    gs->PrimAlphaEnable = GS_SETTING_OFF;
    for (i = 1; i < 3; i++) pilar(&plats[i], 13.0f);
    pilar(&plats[0], 11.0f);
    pilar(&plats[3], 2.2f);                                   /* pedra flutuante */
}
static void draw_map(void)
{
    if (mapa == 0) draw_west();
    else if (mapa == 1) draw_waterfall();
    else draw_storm();
}

/* ---------- VAMPIRO ---------- */
static void cone(V a, V b, V c, V tip, int r, int g, int bl);
static void draw_vampire(const Fighter *f, float run, float attack)
{
    int gold = f->evolution == EVOLUTION_THREE, two = f->evolution == EVOLUTION_TWO, i, s;
    int er = gold ? 255 : 230, eg = gold ? 210 : 30, eb = 30;
    u64 lining = team;
    u64 outer = gold ? RGB(120,20,28) : two ? RGB(70,10,24) : RGB(32,18,48);
    u64 trim = gold ? RGB(255,205,50) : two ? RGB(255,40,50) : lining;
    int tr = gold ? 225 : 46, tg = gold ? 170 : 34, tb = gold ? 40 : 66;     /* tronco */
    int lr = gold ? 190 : 38, lg = gold ? 140 : 32, lb = gold ? 35 : 54;     /* pernas */
    float step = f->grounded ? sinf(t * 11) * 0.8f * run : 0.6f;
    V none = v(0,0,0), hip = v(0, 1.05f, 0), sh = v(0, 1.85f, 0);

    for (s = -1; s <= 1; s += 2) {      /* coxa, joelho, canela e bota */
        float a = step*s, knee = f->grounded ? 0.45f*run*(1.0f - sinf(t*11)*s) : 0.9f;
        block(s*0.21f, 0, 0.62f,1.08f, 0.14f,0.15f, 0.19f,0.19f, hip, a, lr,lg,lb);
        kpv = v(0, 0.62f, 0); kang = knee;
        ball (s*0.21f, 0.62f,0.01f, 0.15f,0.14f,0.16f, hip, a, lr,lg,lb);
        block(s*0.21f, 0, 0.3f,0.62f, 0.12f,0.13f, 0.14f,0.15f, hip, a, lr,lg,lb);
        block(s*0.21f, 0.03f, 0.08f,0.4f, 0.17f,0.19f, 0.16f,0.18f, hip, a, 30,24,40);
        ball (s*0.21f, 0.1f,0.13f, 0.18f,0.12f,0.28f, hip, a, 30,24,40);
        kang = 0;
    }
    block(0,0, 1.0f,1.15f, 0.36f,0.23f, 0.35f,0.22f, none,0, gold?170:70, gold?30:40, 30); /* cinto */
    block(0,0, 1.15f,1.55f, 0.31f,0.2f, 0.4f,0.25f, none,0, tr,tg,tb);       /* abdomen */
    block(0,0, 1.55f,1.95f, 0.4f,0.25f, 0.5f,0.27f, none,0, tr,tg,tb);       /* peito */
    lquad(v(-0.09f,1.02f,0.27f), v(0.09f,1.02f,0.27f), v(0.09f,1.13f,0.27f), v(-0.09f,1.13f,0.27f), RGB(250,205,70));
    ltri(v(-0.22f,1.93f,0.31f), v(0.22f,1.93f,0.31f), v(0,1.35f,0.3f), trim);
    lquad(v(0,1.82f,0.33f), v(0.1f,1.7f,0.33f), v(0,1.58f,0.33f), v(-0.1f,1.7f,0.33f),
          gold ? RGB(230,20,30) : RGB(200,120,255));          /* joia/escudo do peito */
    block(0,0, 1.95f,2.15f, 0.15f,0.14f, 0.13f,0.12f, none,0, 214,196,226);  /* pescoco */

    for (s = -1; s <= 1; s += 2) {      /* bracos; o direito segura a pa */
        float a = s > 0 ? (use_pose ? arm_pose : -0.5f - attack * 2.2f) : -step * s;
        ball (s*0.55f, 1.85f,0, 0.2f,0.19f,0.2f, sh, a, gold?255:two?190:54, gold?200:two?30:40, gold?60:two?40:74);
        block(s*0.6f, 0, 1.48f,1.85f, 0.11f,0.11f, 0.14f,0.14f, sh, a, tr,tg,tb);
        kpv = v(0, 1.48f, 0); kang = s > 0 ? -0.15f : -0.35f - 0.4f*run;
        ball (s*0.6f, 1.48f,0, 0.12f,0.12f,0.12f, sh, a, tr,tg,tb);
        block(s*0.6f, 0, 1.14f,1.48f, 0.09f,0.09f, 0.12f,0.12f, sh, a, tr,tg,tb);
        block(s*0.6f, 0, 1.08f,1.22f, 0.13f,0.13f, 0.12f,0.12f, sh, a, gold?180:110, 24, 40);
        kang = 0;
        ball (s*0.62f, 0.99f,0.08f, 0.12f,0.12f,0.14f, sh, a, 214,196,226);    /* mao */
        if (s > 0) {
            block(0.68f,0.55f, 0.99f,1.07f, 0.05f,0.75f, 0.05f,0.75f, sh, a, 120,66,40);
            lquad(swing(v(0.68f,1.03f,1.2f),sh,a), swing(v(0.98f,1.03f,1.5f),sh,a),
                  swing(v(0.68f,1.03f,2.15f),sh,a), swing(v(0.38f,1.03f,1.5f),sh,a), RGB(185,188,210));
            ltri(swing(v(0.68f,1.04f,1.28f),sh,a), swing(v(0.78f,1.04f,1.5f),sh,a),
                 swing(v(0.68f,1.04f,2.05f),sh,a), RGB(240,245,255));          /* brilho do metal */
        }
        if (gold || two)                /* ombreiras pontudas */
            ltri(v(s*0.4f,2.0f,0), v(s*(gold?1.12f:0.95f),gold?2.45f:2.2f,-0.1f), v(s*0.68f,1.78f,0.22f), trim);
        /* gola alta */
        lquad(v(s*0.12f,1.92f,0.3f), v(s*0.75f,2.68f,-0.1f), v(s*0.45f,2.22f,-0.4f), v(0,1.97f,-0.35f), trim);
        /* orelhas pontudas */
        ltri(v(s*0.46f,2.66f,0), v(s*0.88f,3.05f,-0.08f), v(s*0.47f,2.42f,0), RGB(205,190,222));
    }
    ball(0, 2.58f, 0.02f, 0.47f,0.52f,0.43f, none,0, 224,208,234);
    ball(0, 2.92f,-0.11f, 0.52f,0.36f,0.47f, none,0, gold?255:two?222:44, gold?215:two?216:30, gold?90:two?232:66);   /* cabelo */
    block(0,-0.38f, 2.2f,2.9f, 0.27f,0.1f, 0.41f,0.13f, none,0, gold?230:40, gold?185:26, gold?60:60);
    ltri(v(-0.4f,2.95f,0.44f), v(0.4f,2.95f,0.44f), v(0,2.7f,0.47f), gold?RGB(200,150,40):RGB(30,20,44));
    ltri(v(-0.3f,3.15f,0.2f), v(0.15f,3.58f,0.35f), v(0.4f,3.1f,0.2f), gold?RGB(255,225,100):RGB(48,32,70));
    ball(0, 2.45f,0.44f, 0.055f,0.09f,0.07f, none,0, 214,190,220);             /* nariz */
    for (s = -1; s <= 1; s += 2) {      /* olhos com reflexo, sobrancelhas, presas */
        lquad(v(s*0.09f,2.55f,0.47f), v(s*0.33f,2.64f,0.45f), v(s*0.31f,2.5f,0.46f), v(s*0.12f,2.46f,0.47f), RGB(er,eg,eb));
        lquad(v(s*0.17f,2.57f,0.485f), v(s*0.21f,2.58f,0.485f), v(s*0.21f,2.54f,0.485f), v(s*0.17f,2.53f,0.485f), RGB(255,255,255));
        ltri(v(s*0.05f,2.62f,0.48f), v(s*0.39f,2.77f,0.46f), v(s*0.37f,2.69f,0.47f), RGB(20,12,30));
    }
    lquad(v(-0.14f,2.28f,0.42f), v(0.14f,2.28f,0.42f), v(0.1f,2.21f,0.41f), v(-0.1f,2.21f,0.41f), RGB(90,20,45));
    for (s = -1; s <= 1; s += 2)
        ltri(v(s*0.05f,2.28f,0.43f), v(s*0.1f,2.28f,0.43f), v(s*0.075f,2.18f,0.43f), RGB(255,255,255));

    if (two) {                          /* forma 2: asas, chifres, armadura e garras */
        float bate = sinf(t*(f->grounded ? 4 : 14))*0.28f;
        u64 memb = RGB(150,14,34), memb2 = RGB(92,8,30), osso = RGB(34,10,24);
        for (s = -1; s <= 1; s += 2) {
            V raiz = v(s*0.3f,2.0f,-0.36f), cot = v(s*1.35f,3.05f+bate,-0.8f);
            V p1 = v(s*2.55f,2.75f+bate*1.6f,-1.0f), p2 = v(s*2.05f,1.75f+bate,-0.95f);
            V p3 = v(s*1.35f,1.2f+bate*0.5f,-0.8f), p4 = v(s*0.55f,1.15f,-0.55f);
            ltri(raiz, cot, p1, memb); ltri(raiz, p1, p2, memb2); ltri(raiz, p2, p3, memb); ltri(raiz, p3, p4, memb2);
            lquad(raiz, cot, v(cot.x,cot.y-0.14f,cot.z+0.04f), v(raiz.x,raiz.y-0.16f,raiz.z+0.04f), osso);
            ltri(cot, v(cot.x,cot.y-0.16f,cot.z+0.04f), p1, osso);
            cone(v(s*1.27f,3.04f+bate,-0.8f), v(s*1.45f,3.02f+bate,-0.8f), v(s*1.36f,3.02f+bate,-0.9f),
                 v(s*1.45f,3.55f+bate,-0.85f), 235,220,210);                       /* garra da asa */
            cone(v(s*0.2f,3.02f,0.16f), v(s*0.42f,2.94f,0.1f), v(s*0.3f,3.0f,-0.06f), v(s*0.72f,3.62f,0.12f), 190,28,42);
            cone(v(s*0.42f,2.08f,0.1f), v(s*0.72f,1.96f,0.12f), v(s*0.56f,2.02f,-0.16f), v(s*0.92f,2.52f,0), 150,20,34);
            lquad(v(s*0.04f,1.92f,0.34f), v(s*0.44f,1.86f,0.3f), v(s*0.34f,1.5f,0.32f), v(s*0.04f,1.38f,0.34f), RGB(128,14,30));
            ltri(v(s*0.1f,1.86f,0.36f), v(s*0.38f,1.8f,0.33f), v(s*0.14f,1.74f,0.36f), RGB(255,90,80));
        }
        lquad(v(0,1.8f,0.38f), v(0.11f,1.66f,0.38f), v(0,1.52f,0.38f), v(-0.11f,1.66f,0.38f),
              fmodf(t,0.5f) < 0.25f ? RGB(255,240,200) : RGB(255,60,50));            /* cristal pulsando */
    }

    for (i = 0; i < 8; i++) {           /* capa em 8 tiras e 2 secoes, ondulando */
        float a = (i - 4) / 4.0f, b = (i - 3) / 4.0f;
        float fly = run*0.8f + (f->grounded ? 0.0f : 0.5f);
        float wa = sinf(t*7 + i*0.8f)*(0.08f + 0.08f*fly), wb = sinf(t*7 + i*0.8f + 0.8f)*(0.08f + 0.08f*fly);
        float hem = 0.2f + fly*0.45f + ((i & 1) ? 0.14f : 0.0f);
        V p = v(a*0.6f,1.95f,-0.32f), q = v(b*0.6f,1.95f,-0.32f);
        V m = v(a*1.05f,1.15f,-0.52f - fly*0.4f + wa*0.5f), n = v(b*1.05f,1.15f,-0.52f - fly*0.4f + wb*0.5f);
        V u = v(a*1.5f,hem,-0.6f - fly*0.95f + wa), r = v(b*1.5f,hem,-0.6f - fly*0.95f + wb);
        u64 fold = (i & 1) ? outer : (gold ? RGB(160,34,36) : two ? RGB(98,18,34) : RGB(46,28,68));
        lquad(p, q, n, m, fold); lquad(m, n, r, u, fold);
        p.z += 0.03f; q.z += 0.03f; m.z += 0.03f; n.z += 0.03f; r.z += 0.03f; u.z += 0.03f;
        lquad(p, q, n, m, lining); lquad(m, n, r, u, lining);
    }
}

static Fighter f[4];
/* ---------- LUTADORES: vampiro, lobisomem, robo e dragao ---------- */
static void cone(V a, V b, V c, V tip, int r, int g, int bl)     /* chifre, garra, espinho */
{
    ltri(a, b, tip, RGB(r, g, bl));
    ltri(b, c, tip, RGB(r*3/4, g*3/4, bl*3/4));
    ltri(c, a, tip, RGB(r/2, g/2, bl/2));
}
static void pa_bionica(V sh, float a)
{
    skin = TX_WOOD;
    block(0.68f,0.55f, 0.99f,1.07f, 0.06f,0.75f, 0.06f,0.75f, sh, a, 140,84,48);
    skin = -1;
    lquad(swing(v(0.68f,1.03f,1.2f),sh,a), swing(v(1.06f,1.03f,1.55f),sh,a),
          swing(v(0.68f,1.03f,2.3f),sh,a), swing(v(0.30f,1.03f,1.55f),sh,a), RGB(170,176,204));
    ltri(swing(v(0.68f,1.05f,1.28f),sh,a), swing(v(0.82f,1.05f,1.55f),sh,a),
         swing(v(0.68f,1.05f,2.18f),sh,a), RGB(244,248,255));
}
/* pernas com joelho e pes grandes */
static void pernas(const Fighter *f, float run, float w, int tx, int r, int g, int b, int br, int bg, int bb)
{
    float step = f->grounded ? sinf(t * 11) * 0.8f * run : 0.6f;
    V hip = v(0, 1.05f, 0);
    int s;
    for (s = -1; s <= 1; s += 2) {
        float a = step*s, knee = f->grounded ? 0.45f*run*(1.0f - sinf(t*11)*s) : 0.9f;
        float x = s*0.24f;
        skin = tx;
        block(x, 0, 0.6f,1.1f, 0.14f*w,0.15f*w, 0.21f*w,0.21f*w, hip, a, r,g,b);
        kpv = v(0, 0.62f, 0); kang = knee;
        ball (x, 0.6f,0.01f, 0.15f*w,0.14f*w,0.16f*w, hip, a, r,g,b);
        block(x, 0.02f, 0.24f,0.6f, 0.2f*w,0.22f*w, 0.13f*w,0.14f*w, hip, a, r,g,b);
        ball (x, 0.14f,0.13f, 0.24f*w,0.17f,0.36f*w, hip, a, br,bg,bb);        /* pe */
        kang = 0; skin = -1;
    }
}
/* bracos com antebraco grosso e maos grandes; o direito segura a pa */
static void bracos(float run, float attack, float w, int tx, int r, int g, int b, int mr, int mg, int mb)
{
    float step = sinf(t * 11) * 0.8f * run;
    V sh = v(0, 1.85f, 0);
    int s;
    for (s = -1; s <= 1; s += 2) {
        float a = s > 0 ? (use_pose ? arm_pose : -0.5f - attack * 2.2f) : -step * s - 0.12f;
        skin = tx;
        ball (s*0.58f, 1.84f,0, 0.22f*w,0.21f*w,0.22f*w, sh, a, r,g,b);
        block(s*0.64f, 0, 1.48f,1.84f, 0.11f*w,0.11f*w, 0.15f*w,0.15f*w, sh, a, r,g,b);
        kpv = v(0, 1.48f, 0); kang = s > 0 ? -0.15f : -0.45f - 0.4f*run;
        block(s*0.64f, 0, 1.08f,1.5f, 0.17f*w,0.17f*w, 0.11f*w,0.11f*w, sh, a, r,g,b);
        kang = 0;
        ball (s*0.66f, 0.99f,0.08f, 0.18f*w,0.17f*w,0.2f*w, sh, a, mr,mg,mb);
        skin = -1;
        if (s > 0) pa_bionica(sh, a);
    }
}
static void olhos(float y, float z, float dx, int r, int g, int b)
{
    int s;
    for (s = -1; s <= 1; s += 2) {
        lquad(v(s*(dx-0.11f),y+0.03f,z), v(s*(dx+0.13f),y+0.12f,z-0.02f), v(s*(dx+0.11f),y-0.04f,z-0.01f), v(s*(dx-0.08f),y-0.08f,z), RGB(r,g,b));
        lquad(v(s*(dx-0.02f),y+0.04f,z+0.02f), v(s*(dx+0.03f),y+0.06f,z+0.02f), v(s*(dx+0.03f),y-0.04f,z+0.02f), v(s*(dx-0.02f),y-0.05f,z+0.02f), RGB(20,8,12));
        ltri(v(s*(dx-0.14f),y+0.07f,z+0.03f), v(s*(dx+0.17f),y+0.24f,z), v(s*(dx+0.15f),y+0.14f,z+0.01f), RGB(20,12,26));
    }
}
static void draw_wolf(const Fighter *f, float run, float attack)
{
    int e = f->evolution, i, s;
    int r = e==2 ? 250 : e==1 ? 170 : 168, g = e==2 ? 190 : e==1 ? 74 : 132, b = e==2 ? 50 : e==1 ? 60 : 98;
    V none = v(0,0,0), tail = v(0,1.1f,-0.2f);
    pernas(f, run, 1.1f, TX_FUR, r,g,b, r*3/4,g*3/4,b*3/4);
    skin = TX_FUR;
    block(0,0, 1.0f,1.45f, 0.3f,0.22f, 0.36f,0.25f, none,0, r,g,b);
    ball(0, 1.72f, 0.02f, 0.6f,0.45f,0.38f, none,0, r,g,b);                  /* peito largo */
    ball(0, 1.62f, 0.2f, 0.36f,0.4f,0.24f, none,0, 236,218,186);
    ball(0, 2.45f, 0.08f, 0.45f,0.42f,0.42f, none,0, r,g,b);                 /* cabeca */
    ball(0, 2.3f, 0.46f, 0.24f,0.18f,0.34f, none,0, 236,218,186);            /* focinho */
    for (i = 0; i < 4; i++)                                                  /* cauda peluda */
        ball(0, 1.1f + i*0.06f, -0.4f - i*0.27f, 0.2f - i*0.025f, 0.2f - i*0.025f, 0.24f,
             tail, sinf(t*6 + i)*0.12f, i==3?236:r, i==3?218:g, i==3?186:b);
    skin = -1;
    ball(0, 2.36f, 0.8f, 0.09f,0.07f,0.07f, none,0, 40,26,30);
    olhos(2.56f, 0.5f, 0.19f, 255, e ? 60 : 206, 30);
    for (s = -1; s <= 1; s += 2) {
        cone(v(s*0.14f,2.76f,0.12f), v(s*0.46f,2.62f,0.1f), v(s*0.28f,2.7f,-0.14f), v(s*0.46f,3.28f,0), r,g,b);
        ltri(v(s*0.22f,2.76f,0.15f), v(s*0.4f,2.68f,0.14f), v(s*0.41f,3.05f,0.08f), RGB(220,130,130));
        cone(v(s*0.38f,2.42f,0.2f), v(s*0.36f,2.18f,0.2f), v(s*0.36f,2.3f,-0.05f), v(s*0.76f,2.14f,0.05f), r,g,b);   /* costeletas */
        ltri(v(s*0.05f,2.2f,0.7f), v(s*0.14f,2.21f,0.68f), v(s*0.09f,2.06f,0.7f), RGB(255,255,255));
    }
    lquad(v(-0.4f,1.18f,0.3f), v(0.4f,1.18f,0.3f), v(0.4f,1.04f,0.3f), v(-0.4f,1.04f,0.3f), team);
    bracos(run, attack, 1.15f, TX_FUR, r,g,b, 236,218,186);
}
static void draw_robot(const Fighter *f, float run, float attack)
{
    int e = f->evolution, s;
    int r = e==2 ? 255 : e==1 ? 230 : 176, g = e==2 ? 202 : e==1 ? 70 : 192, b = e==2 ? 60 : e==1 ? 64 : 214;
    V none = v(0,0,0);
    u64 luz = fmodf(t,0.8f) < 0.4f ? RGB(120,255,240) : RGB(40,200,220);
    pernas(f, run, 1.15f, TX_METAL, r,g,b, 76,82,108);
    skin = TX_METAL;
    block(0,0, 0.98f,1.3f, 0.3f,0.22f, 0.22f,0.17f, none,0, 90,96,120);
    block(0,0, 1.3f,2.05f, 0.32f,0.24f, 0.56f,0.34f, none,0, r,g,b);
    ball(0, 2.45f, 0.02f, 0.4f,0.38f,0.38f, none,0, r,g,b);
    for (s = -1; s <= 1; s += 2) {
        ball(s*0.4f, 2.45f, 0, 0.13f,0.17f,0.17f, none,0, 90,96,120);       /* fones */
        block(s*0.3f,-0.34f, 1.45f,2.15f, 0.11f,0.11f, 0.14f,0.14f, none,0, 90,96,120);  /* jatos */
    }
    skin = -1;
    lquad(v(-0.32f,2.56f,0.4f), v(0.32f,2.56f,0.4f), v(0.27f,2.38f,0.41f), v(-0.27f,2.38f,0.41f), RGB(16,20,40));
    lquad(v(-0.24f,2.51f,0.43f), v(0.24f,2.51f,0.43f), v(0.2f,2.43f,0.43f), v(-0.2f,2.43f,0.43f), e ? RGB(255,90,60) : luz);
    lquad(v(0,1.92f,0.4f), v(0.17f,1.74f,0.39f), v(0,1.56f,0.37f), v(-0.17f,1.74f,0.39f), team);
    lquad(v(0,1.83f,0.43f), v(0.08f,1.74f,0.43f), v(0,1.65f,0.42f), v(-0.08f,1.74f,0.43f), luz);
    cone(v(-0.07f,2.8f,0.05f), v(0.07f,2.8f,0.05f), v(0,2.8f,-0.08f), v(0,3.3f,0), 90,96,120);
    ball(0, 3.3f, 0, 0.09f,0.09f,0.09f, none,0, 255,80,60);
    bracos(run, attack, 1.25f, TX_METAL, r,g,b, 76,82,108);
}
static void draw_dragon(const Fighter *f, float run, float attack)
{
    int e = f->evolution, i, s;
    int r = e==2 ? 250 : e==1 ? 200 : 74, g = e==2 ? 196 : e==1 ? 60 : 168, b = e==2 ? 48 : e==1 ? 96 : 86;
    V none = v(0,0,0), tail = v(0,1.1f,-0.2f), wg = v(0,1.9f,-0.3f);
    pernas(f, run, 1.2f, TX_ROOF, r,g,b, r*3/4,g*3/4,b*3/4);
    skin = TX_ROOF;
    ball(0, 1.45f, 0, 0.46f,0.55f,0.4f, none,0, r,g,b);
    ball(0, 1.9f, 0.04f, 0.4f,0.34f,0.32f, none,0, r,g,b);
    ball(0, 2.52f, 0.1f, 0.47f,0.42f,0.42f, none,0, r,g,b);
    ball(0, 2.38f, 0.48f, 0.32f,0.22f,0.34f, none,0, r,g,b);                  /* focinho */
    for (i = 0; i < 5; i++)
        ball(0, 1.05f - i*0.09f, -0.4f - i*0.28f, 0.24f - i*0.038f, 0.22f - i*0.034f, 0.25f,
             tail, sinf(t*5 + i*0.7f)*0.15f, r,g,b);
    skin = -1;
    ball(0, 1.42f, 0.22f, 0.29f,0.45f,0.22f, none,0, 244,218,140);            /* barriga */
    olhos(2.66f, 0.51f, 0.2f, 255, 222, 50);
    for (s = -1; s <= 1; s += 2) {
        float flap = sinf(t*(f->grounded ? 4 : 16))*0.25f;
        V raiz = v(s*0.28f,1.98f,-0.32f), alto = v(s*1.15f,2.85f+flap,-1.15f);
        V p1 = v(s*1.3f,2.0f+flap,-1.55f), p2 = v(s*0.95f,1.7f+flap*0.5f,-1.1f), p3 = v(s*0.65f,1.35f,-0.75f);
        ltri(raiz, alto, p1, team); ltri(raiz, p1, p2, team); ltri(raiz, p2, p3, team);
        ltri(raiz, v(alto.x,alto.y+0.08f,alto.z), alto, RGB(r,g,b));
        cone(v(s*0.2f,2.84f,0.1f), v(s*0.38f,2.76f,0.08f), v(s*0.28f,2.82f,-0.1f), v(s*0.5f,3.34f,-0.28f), 244,226,180);
        ball(s*0.1f, 2.45f, 0.8f, 0.04f,0.04f,0.03f, none,0, 30,20,30);
        ltri(v(s*0.12f,2.24f,0.72f), v(s*0.22f,2.26f,0.66f), v(s*0.17f,2.11f,0.69f), RGB(255,255,255));
    }
    for (i = 0; i < 4; i++)                                                   /* espinhos */
        cone(v(-0.09f,2.75f-i*0.42f,-0.28f), v(0.09f,2.75f-i*0.42f,-0.28f), v(0,2.55f-i*0.42f,-0.32f),
             v(0,2.8f-i*0.42f,-0.72f), 244,170,70);
    (void)wg;
    bracos(run, attack, 1.05f, TX_ROOF, r,g,b, r*3/4,g*3/4,b*3/4);
}
static void draw_char(int i, float run, float attack)
{
    if (i == 0) draw_vampire(&f[i], run, attack);
    else if (i == 1) draw_wolf(&f[i], run, attack);
    else if (i == 2) draw_robot(&f[i], run, attack);
    else draw_dragon(&f[i], run, attack);
}

/* ---------- EFEITOS (brilho aditivo) ---------- */
static void disc(float x, float y, float z, float rx, float ry, u64 in, u64 out)
{
    int i, d = lod ? 2 : 1;
    for (i = 0; i < BU; i += d)
        gtri(v(x,y,z), v(x+rx*bc[i], y+ry*bs[i], z), v(x+rx*bc[i+d], y+ry*bs[i+d], z), in, out, out);
}
static void ring(float x, float y, float z, float rx, float ry, float w, u64 in, u64 out);
static void beam(float x0, float y0, float x1, float y1, float z, float w, u64 c0, u64 c1);
static void bolt(float x, float y, float len, float z, int seed, u64 c);
static void draw_aura(const Fighter *f)
{
    int gold = f->evolution == EVOLUTION_THREE;
    int r = 255, g = gold ? 190 : 30, b = gold ? 30 : 60, i, n = gold ? 17 : 13;
    float x0 = f->x, y0 = f->y, pulse = 0.5f + 0.5f*sinf(t*7);
    disc(x0, y0+1.4f, 0.6f, 1.8f+0.2f*pulse, 2.5f+0.2f*pulse, GLOW(r,g,b,0x3c), GLOW(r,g,b,0));
    if (gold)                                            /* raios girando atras */
        for (i = 0; i < 10; i++) {
            float a = i*0.6283f + t*0.9f, len = (i&1) ? 3.2f : 2.3f;
            beam(x0, y0+1.6f, x0+len*cosf(a), y0+1.6f+len*sinf(a), 0.7f, 0.28f, GLOW(255,220,90,0x48), GLOW(255,180,0,0));
        }
    for (i = 0; i < n; i++) {                            /* chamas em duas camadas */
        float x = (i-n/2)*0.15f;
        float h = (gold?4.2f:3.5f) - fabsf(x)*1.7f + sinf(t*13 + i*2.3f)*0.55f;
        float sway = sinf(t*9 + i)*0.2f;
        gtri(v(x0+x-0.25f, y0, 0.5f), v(x0+x*1.4f+sway, y0+h, 0.5f), v(x0+x+0.25f, y0, 0.5f),
             GLOW(r,g,b,0x48), GLOW(r,g,b,0), GLOW(r,g,b,0x48));
        gtri(v(x0+x-0.12f, y0, 0.45f), v(x0+x*1.2f+sway*0.6f, y0+h*0.6f, 0.45f), v(x0+x+0.12f, y0, 0.45f),
             GLOW(255,gold?250:140,gold?180:90,0x38), GLOW(r,g,b,0), GLOW(255,gold?250:140,gold?180:90,0x38));
    }
    for (i = 0; i < (gold?18:12); i++) {                 /* brasas subindo */
        float p = fmodf(t*1.6f + i*0.37f, 1.0f), a = i*2.4f + t*2;
        disc(x0 + cosf(a)*(0.6f+p*0.7f), y0 + p*3.9f, -0.7f, 0.09f, 0.16f,
             GLOW(255,gold?245:120,gold?150:90,(int)(0x80*(1-p))), GLOW(r,g,b,0));
    }
    for (i = 0; i < (gold?4:2); i++)                     /* eletricidade */
        if (((int)(t*9) + i*3) % 4 < 2)
            bolt(x0 + (i&1 ? 0.75f : -0.75f) + (i>1 ? (i&1 ? 0.25f : -0.25f) : 0), y0 + 0.3f + (i>1), 1.6f, -0.7f, i,
                 gold ? GLOW(255,255,200,0x70) : GLOW(255,110,160,0x70));
    ring(x0, y0+0.08f, -0.2f, 1.1f+0.25f*pulse, 0.3f+0.07f*pulse, 0.7f, GLOW(r,g,b,0x60), GLOW(r,g,b,0));
    if (gold) {
        float p = fmodf(t*1.3f, 1.0f);
        ring(x0, y0+0.08f, -0.2f, 0.6f+1.7f*p, 0.16f+0.45f*p, 0.82f, GLOW(255,240,150,(int)(0x60*(1-p))), GLOW(r,g,b,0));
        for (i = 0; i < 3; i++) {                        /* esferas em orbita */
            float a = t*4 + i*2.094f;
            float ox = x0 + 1.15f*cosf(a), oy = y0 + 1.5f + 0.3f*sinf(a), oz = 0.75f*sinf(a);
            disc(ox, oy, oz, 0.3f, 0.3f, GLOW(255,220,80,0x70), GLOW(255,150,0,0));
            disc(ox, oy, oz-0.05f, 0.09f, 0.09f, GLOW(255,255,255,0x80), GLOW(255,230,120,0x60));
        }
    }
}
/* anel achatado (chao) ou em pe */
static void ring(float x, float y, float z, float rx, float ry, float w, u64 in, u64 out)
{
    int i, d = lod ? 2 : 1;
    for (i = 0; i < BU; i += d) {
        V A = v(x+rx*bc[i], y+ry*bs[i], z), B = v(x+rx*bc[i+d], y+ry*bs[i+d], z);
        V C = v(x+rx*w*bc[i+d], y+ry*w*bs[i+d], z), D = v(x+rx*w*bc[i], y+ry*w*bs[i], z);
        gtri(A, B, C, out, out, in); gtri(A, C, D, out, in, in);
    }
}
/* faixa de luz entre dois pontos, afinando na ponta */
static void beam(float x0, float y0, float x1, float y1, float z, float w, u64 c0, u64 c1)
{
    float dx = x1-x0, dy = y1-y0, l = sqrtf(dx*dx+dy*dy), nx, ny;
    if (l < 0.01f) return;
    nx = -dy/l*w; ny = dx/l*w;
    gtri(v(x0+nx,y0+ny,z), v(x0-nx,y0-ny,z), v(x1,y1,z), c0, c0, c1);
}
static void bolt(float x, float y, float len, float z, int seed, u64 c)
{
    int i, q = (int)(t*18) + seed*7;
    float px = x, py = y;
    for (i = 0; i < 4; i++) {
        float nx = x + (((q*(i+3)*37) % 11) - 5)*0.09f, ny = y + len*(i+1)/4;
        beam(px, py, nx, ny, z, 0.07f, c, c);
        px = nx; py = ny;
    }
}
static void slash(const Fighter *f, float dir, float atq)
{
    int i, e = f->evolution;
    int hr = e ? 255 : 230, hg = e==2 ? 245 : e==1 ? 190 : 210, hb = e==2 ? 170 : e==1 ? 190 : 255;
    int lr = e ? 255 : 120, lg = e==2 ? 170 : e==1 ? 20 : 40, lb = e==2 ? 0 : e==1 ? 50 : 255;
    float k = 1 - atq, desce, some, ini, fim, cx = f->x + dir*0.35f, cy = f->y + 1.55f;
    if (k < 0.32f || k > 0.74f) return;                 /* rastro so quando a pa desce */
    desce = (k - 0.32f)/0.16f; if (desce > 1) desce = 1;
    some = k > 0.48f ? (k - 0.48f)/0.26f : 0;
    fim = 2.2f - 2.85f*desce;                           /* ponta: onde a pa esta */
    ini = 2.2f - 2.2f*some; if (ini < fim + 0.1f) ini = fim + 0.1f;
    for (i = 0; i < 10; i++) {
        float a = ini + (fim-ini)*i/10, n = ini + (fim-ini)*(i+1)/10;
        int al = (int)((0x18 + i*11)*(1-some));
        V A = v(cx+dir*2.3f*cosf(a), cy+1.9f*sinf(a), -0.8f), B = v(cx+dir*2.3f*cosf(n), cy+1.9f*sinf(n), -0.8f);
        V C = v(cx+dir*1.1f*cosf(n), cy+0.9f*sinf(n), -0.8f), D = v(cx+dir*1.1f*cosf(a), cy+0.9f*sinf(a), -0.8f);
        gtri(A, B, C, GLOW(hr,hg,hb,al), GLOW(hr,hg,hb,al), GLOW(lr,lg,lb,0));
        gtri(A, C, D, GLOW(hr,hg,hb,al), GLOW(lr,lg,lb,0), GLOW(lr,lg,lb,0));
    }
}
static void bat(float x, float y, float z, float dir, float flap, float sz)
{
    V p = v(x, y, z);
    tri(p, v(x-0.6f*sz, y+flap*sz, z), v(x-0.2f*sz, y-0.2f*sz, z), GLOW(190,120,255,0x80));
    tri(p, v(x+0.6f*sz, y+flap*sz, z), v(x+0.2f*sz, y-0.2f*sz, z), GLOW(190,120,255,0x80));
    tri(v(x+dir*0.3f*sz, y, z), v(x, y+0.16f*sz, z), v(x, y-0.16f*sz, z), GLOW(255,70,150,0x80));
}
static void forma2(const Fighter *f)
{
    int i;
    for (i = 0; i < 4; i++) {                      /* morcegos vermelhos em volta */
        float a = t*2.6f + i*1.5708f;
        float x = f->x + 1.9f*cosf(a), y = f->y + 1.7f + 0.5f*sinf(a*2), z = 0.9f*sinf(a);
        disc(x, y, z, 0.3f, 0.25f, GLOW(255,30,50,0x50), GLOW(255,0,40,0));
        bat(x, y, z - 0.05f, -sinf(a) > 0 ? 1.0f : -1.0f, 0.25f*sinf(t*22 + i), 0.6f);
    }
}
/* (x,y) = frente da onda; k vai de 0 a 1 durante o voo */
static void bat_wave(float x, float y, float dir, float k)
{
    int i, n = lod ? 14 : 26;
    float grow = 0.6f + (k < 0.3f ? k*3.0f : 0.9f), fade = k > 0.75f ? (1-k)*4 : 1;
    disc(x-dir*0.5f, y, -0.5f, 1.3f*grow*fade, 1.5f*grow*fade, GLOW(170,60,255,0x60), GLOW(90,0,200,0));
    for (i = 0; i < 3; i++)                                 /* rastro */
        disc(x-dir*(1.6f+i*1.1f), y, -0.4f, 1.0f*fade, (1.0f-i*0.25f)*fade, GLOW(130,40,220,0x38-i*0x10), GLOW(60,0,150,0));
    for (i = 0; i < n; i++) {
        float back = (i % 9)*0.45f, lane = ((i*7) % 11 - 5)/5.0f;
        float by = y + lane*(0.5f + back*0.3f)*grow + sinf(t*14 + i)*0.18f;
        bat(x - dir*back, by, -0.7f - (i&3)*0.08f, dir, 0.25f*sinf(t*30 + i*1.7f), (0.8f + (i%3)*0.2f)*fade);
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
    if (mapa == 0) {                       /* parede invisivel nas cercas */
        if (f->x < -19.8f) f->x = -19.8f;
        if (f->x >  19.8f) f->x =  19.8f;
    }
    f->velocity_y -= (f->velocity_y < 0 ? 30.0f : 24.0f) * dt;     /* cai mais rapido do que sobe */
    if (f->velocity_y < -26.0f) f->velocity_y = -26.0f;
    f->y += f->velocity_y * dt;
    f->grounded = 0;
    for (i = 0; i < NPLAT; i++) {
        const Plat *p = &plats[i];
        if (f->velocity_y <= 0 && old >= p->y && f->y <= p->y &&
            f->x >= p->x0 && f->x <= p->x1 && f->z >= p->z0 && f->z <= p->z1) {
            f->y = p->y; f->velocity_y = 0; f->grounded = 1; f->jump_count = 0;
        }
    }
    
}

static float yaw[4], atk[4], spc[4], dsh[4], stun[4], clock_left;
static int score[4], guard[4], paused, item, dif = 1, help;
#define DASH_WAIT 0.5f             /* segundos de espera depois do dash */
static float dcd[4];               /* recarga do dash */
#define KO_TIME 1.2f
static struct { float x, y, t; } ko[4];   /* onde cada um morreu e tempo do aviso */
#define ORBS 5
static const float orbs_mapa[3][ORBS][2] = {
    {{-15,0.9f},{-6,0.9f},{15.7f,4.3f},{0,4.3f},{-7.7f,4.3f}},
    {{-6,0.9f},{-2,0.9f},{4,0.9f},{3,4.7f},{-5.6f,3.9f}},
    {{-8.4f,2.9f},{-3,0.9f},{3,0.9f},{8.4f,2.9f},{0,5.1f}}};
static float orb[ORBS][2];
static float orb_wait[ORBS];
static struct { float x, y, life; } fx[8];
static int fx_next;
#define TRANS 1.3f
#define TRAIL 8
static float trans[4], upk[4], dive[4];     /* transformando, golpe p/ cima, mergulho */
#define BAT_TIME 1.0f
#define BAT_SPEED 15.0f
static struct { float x, y, dir, life; int mask; } onda[4];
static int hitmask[4], air_up[4];
static struct { float x, y; } trail[4][TRAIL];
static struct { float x, y, life; } wave[8];  /* ondas de impacto no chao */
static int wave_next;
static void shock(float x, float y)
{
    wave[wave_next].x = x; wave[wave_next].y = y; wave[wave_next].life = 0.45f;
    wave_next = (wave_next + 1) % 8;
}
static float tumb[4], spin[4], land[4], flash[4], air[4], passo_t[4];
static float hitstop, shake;
enum { P_SANGUE, P_OLEO, P_FAISCA, P_POEIRA };
#define NPART 120
#define NMANCHA 28
static struct { float x, y, z, vx, vy, life; int tipo; } part[NPART];
static struct { float x, y, z, r, life; int tipo; } mancha[NMANCHA];
static int part_next, mancha_next;
static float sorte(float a, float b) { return a + (b-a)*(rand() % 1001)/1000.0f; }
static void jorro(float x, float y, int tipo, int n, float dir, float forca)
{
    int k;
    for (k = 0; k < n; k++) {
        int i = part_next;
        part_next = (part_next + 1) % NPART;
        part[i].x = x; part[i].y = y; part[i].z = sorte(-0.8f, 0.5f); part[i].tipo = tipo;
        part[i].vx = dir*sorte(1.0f, forca) + sorte(-2.5f, 2.5f);
        part[i].vy = tipo == P_POEIRA ? sorte(0.4f, 2.2f) : sorte(-1.0f, forca*0.8f);
        part[i].life = tipo == P_POEIRA ? sorte(0.25f, 0.45f) : tipo == P_FAISCA ? sorte(0.15f, 0.35f) : sorte(0.6f, 1.3f);
    }
}
static void particulas_update(float dt)
{
    int i, k;
    for (i = 0; i < NPART; i++) if (part[i].life > 0) {
        float old = part[i].y;
        int liquido = part[i].tipo == P_SANGUE || part[i].tipo == P_OLEO;
        part[i].life -= dt;
        part[i].vy -= (part[i].tipo == P_POEIRA ? 2.0f : 26.0f) * dt;
        part[i].x += part[i].vx*dt; part[i].y += part[i].vy*dt;
        for (k = 0; liquido && k < NPLAT; k++)              /* pingo vira mancha no chao */
            if (part[i].vy < 0 && old >= plats[k].y && part[i].y <= plats[k].y &&
                part[i].x >= plats[k].x0 && part[i].x <= plats[k].x1) {
                int m = mancha_next;
                mancha_next = (mancha_next + 1) % NMANCHA;
                mancha[m].x = part[i].x; mancha[m].y = plats[k].y; mancha[m].z = part[i].z;
                mancha[m].r = sorte(0.14f, 0.34f); mancha[m].life = 6.0f; mancha[m].tipo = part[i].tipo;
                part[i].life = 0;
                break;
            }
    }
    for (i = 0; i < NMANCHA; i++) if (mancha[i].life > 0) mancha[i].life -= dt;
}
static void desenha_manchas(void)
{
    int i;
    for (i = 0; i < NMANCHA; i++) if (mancha[i].life > 0) {
        float x = mancha[i].x, y = mancha[i].y + 0.03f, z = mancha[i].z;
        float r = mancha[i].r * (mancha[i].life < 1.5f ? mancha[i].life/1.5f : 1.0f);
        u64 c = mancha[i].tipo == P_OLEO ? RGB(22,18,26) : RGB(128,6,16);
        quad(v(x-r*1.6f,y,z), v(x,y,z+r*1.4f), v(x+r*1.6f,y,z), v(x,y,z-r*1.4f), c);
    }
}
static void desenha_particulas(void)
{
    int i;
    for (i = 0; i < NPART; i++) if (part[i].life > 0) {
        float x = part[i].x, y = part[i].y, z = part[i].z - 0.4f;
        float vx = part[i].vx*0.035f, vy = part[i].vy*0.035f, r = 0.11f;
        u64 c;
        if (part[i].tipo == P_SANGUE) c = (i & 1) ? RGB(215,12,24) : RGB(150,4,14);
        else if (part[i].tipo == P_OLEO) c = (i % 5) ? RGB(24,18,28) : RGB(112,88,40);
        else if (part[i].tipo == P_FAISCA) { c = RGB(255,230,110); r = 0.06f; vx *= 2; vy *= 2; }
        else { c = RGB(206,176,140); r = 0.05f + part[i].life*0.4f; vx = vy = 0; }
        quad(v(x-r,y,z), v(x,y+r,z), v(x+r+0.001f,y,z), v(x,y-r,z), c);
        if (part[i].tipo != P_POEIRA) tri(v(x-r*0.7f,y,z), v(x+r*0.7f,y,z), v(x-vx,y-vy,z), c);   /* rastro da gota */
    }
}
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
    if (trans[i] > 0 || stun[i] > 0 || f[i].energy < 100 || f[i].evolution == EVOLUTION_THREE) return;
    f[i].energy = 0; trans[i] = TRANS;          /* invulneravel ate o fim */
    atk[i] = dsh[i] = upk[i] = dive[i] = 0; guard[i] = 0;
    f[i].velocity_x = f[i].velocity_y = f[i].velocity_z = 0;
    shock(f[i].x, f[i].y);
}
static void transform_update(int i, float dt)
{
    float before = trans[i];
    trans[i] -= dt;
    f[i].velocity_x = f[i].velocity_y = f[i].velocity_z = 0;
    if (before > TRANS*0.45f && trans[i] <= TRANS*0.45f) {   /* clarao: muda de fase */
        f[i].evolution = (Evolution)(f[i].evolution + 1);
        burst(f[i].x, f[i].y + 1.2f); shock(f[i].x, f[i].y);
    }
    if (trans[i] <= 0) { trans[i] = 0; burst(f[i].x, f[i].y + 1.8f); shock(f[i].x, f[i].y); }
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
    for (i = 0; i < NPLAT; i++)
        if (p->x >= plats[i].x0 && p->x <= plats[i].x1 && plats[i].y <= p->y + 0.1f && plats[i].y > g)
            g = plats[i].y;
    if (g < -50) return;
    for (i = 0; i < 8; i++) {
        float a = i * 0.7854f, n = a + 0.7854f;
        gtri(v(p->x, g+0.03f, 0), v(p->x+1.05f*cosf(a), g+0.03f, 0.85f*sinf(a)),
             v(p->x+1.05f*cosf(n), g+0.03f, 0.85f*sinf(n)), GLOW(16,10,28,0x80), GLOW(16,10,28,0), GLOW(16,10,28,0));
    }
}
static void text(float x, float y, const char *s, u64 c);
static void retrato(int i, float x, float y)
{
    if (i == 0) {                                   /* vampiro */
        box2(x+8, y+8, 20, 24, RGB(214,202,232)); box2(x+6, y+4, 24, 9, RGB(30,20,44));
        box2(x+11, y+17, 5, 3, RGB(200,20,20)); box2(x+20, y+17, 5, 3, RGB(200,20,20));
    } else if (i == 1) {                            /* lobisomem */
        box2(x+6, y+3, 6, 9, RGB(150,110,80)); box2(x+24, y+3, 6, 9, RGB(150,110,80));
        box2(x+7, y+9, 22, 20, RGB(168,132,98)); box2(x+13, y+22, 10, 11, RGB(236,218,186));
        box2(x+11, y+15, 5, 3, RGB(255,210,30)); box2(x+20, y+15, 5, 3, RGB(255,210,30));
        box2(x+16, y+22, 4, 3, RGB(40,26,30));
    } else if (i == 2) {                            /* robo */
        box2(x+17, y+2, 2, 7, RGB(90,96,120)); box2(x+15, y+1, 6, 4, RGB(255,80,60));
        box2(x+7, y+8, 22, 24, RGB(176,192,214)); box2(x+10, y+15, 16, 7, RGB(16,20,40));
        box2(x+12, y+17, 12, 3, RGB(120,255,240));
    } else {                                        /* dragao */
        box2(x+7, y+2, 4, 10, RGB(244,226,180)); box2(x+25, y+2, 4, 10, RGB(244,226,180));
        box2(x+7, y+8, 22, 20, RGB(74,168,86)); box2(x+10, y+22, 16, 11, RGB(74,168,86));
        box2(x+10, y+14, 6, 4, RGB(255,222,50)); box2(x+20, y+14, 6, 4, RGB(255,222,50));
    }
}
/* "1P" sobre o jogador e "R1" piscando quando a barra enche */
static void marcadores(void)
{
    float sx, sy; int sz, i;
    if (!project(v(f[0].x, f[0].y + 3.35f, 0), &sx, &sy, &sz) || trans[0] > 0) return;
    if (sy < 66) sy = 66;
    if (f[0].energy >= 100) {
        float q = sy - 40 + 4*sinf(t*9);
        u64 c = fmodf(t,0.4f) < 0.2f ? RGB(255,150,20) : RGB(255,205,50);
        box2(sx-22, q-4, 44, 30, RGB(60,24,8)); box2(sx-19, q-1, 38, 24, c);
        {
            static const unsigned char letra[2][7] = {{0x1E,0x11,0x11,0x1E,0x14,0x12,0x11},
                                                      {0x04,0x0C,0x04,0x04,0x04,0x04,0x0E}};
            int k, l, c2;
            for (k = 0; k < 2; k++)
                for (l = 0; l < 7; l++)
                    for (c2 = 0; c2 < 5; c2++)
                        if (letra[k][l] & (16 >> c2))
                            box2(sx-16 + k*18 + c2*3, q+1 + l*3, 3, 3, RGB(30,40,130));
        }
        for (i = 0; i < 5; i++) box2(sx-12+i*3, q+26+i*3, 24-i*6, 3, c);
    } else
        text(sx-13, sy-10, "1P", RGB(255,70,60));
}
static void hud(void)
{
    int i, k, s = (int)clock_left;
    float y = gs->Height - 66;
    box2(270, 24, 82, 32, RGB(16,10,24));
    digit(280, 30, s/60); box2(298,35,3,3,RGB(255,255,255)); box2(298,43,3,3,RGB(255,255,255));
    digit(306, 30, (s%60)/10); digit(326, 30, s%10);
    for (i = 0; i < 4; i++) {
        float x = 14 + i*154, pronto = dcd[i] > 0 ? 1.0f - dcd[i]/DASH_WAIT : 1.0f;
        u64 c = RGB(cor[i][0],cor[i][1],cor[i][2]);
        box2(x-3, y-3, 156-6, 64, RGB(10,6,16));                     /* contorno */
        box2(x, y, 144, 58, c);
        box2(x+44, y+3, 97, 52, RGB(24,20,34));
        box2(x+4, y+1, 36, 36, RGB(cor[i][0]/3,cor[i][1]/3,cor[i][2]/3));
        retrato(i, x+4, y+1);
        digit(x+10, y+44 - 6, i+1);                                  /* numero do lutador */
        box2(x+48, y+7, 88, 11, RGB(60,30,34));                      /* vida */
        if (f[i].health > 0) box2(x+49, y+8, 0.86f*f[i].health, 9, RGB(255,96,40));
        box2(x+48, y+21, 88, 7, RGB(34,40,62));                      /* energia */
        box2(x+49, y+22, 0.86f*f[i].energy, 5, (f[i].energy >= 100 && fmodf(t,0.3f) < 0.15f) ? RGB(255,255,255) : RGB(40,160,255));
        box2(x+48, y+30, 88*pronto, 2, pronto >= 1.0f ? RGB(90,230,110) : RGB(150,150,160));  /* dash */
        for (k = 0; k < 3; k++)                                      /* nivel da transformacao */
            box2(x+49 + k*11, y+39, 8, 8, k <= (int)f[i].evolution ? RGB(255,205,50) : RGB(70,62,84));
        if (score[i] > 9) digit(x+108, y+34, score[i]/10 % 10);
        digit(x+124, y+34, score[i] % 10);
    }
}

static void respawn(int i)
{
    fighter_reset(&f[i]);
    f[i].x = (i & 1) ? 3.0f + i : -3.0f - i;
    f[i].z = 0; yaw[i] = (i & 1) ? -2.1f : 2.1f;
    stun[i] = atk[i] = spc[i] = dsh[i] = dcd[i] = 0;
    trans[i] = upk[i] = dive[i] = 0; hitmask[i] = air_up[i] = 0;
    onda[i].life = 0;
    guard[i] = 0;
    tumb[i] = spin[i] = land[i] = flash[i] = air[i] = passo_t[i] = 0;
    { int k; for (k = 0; k < TRAIL; k++) { trail[i][k].x = f[i].x; trail[i][k].y = f[i].y; } }
}
/* morte: mostra KO e volta um nivel de transformacao (3 -> 2 -> basico) */
static void knockout(int i)
{
    Evolution nivel = f[i].evolution;
    ko[i].x = f[i].x; ko[i].y = f[i].y + 1.5f; ko[i].t = KO_TIME;   /* antes de renascer */
    respawn(i);
    if (nivel > EVOLUTION_BASIC) f[i].evolution = (Evolution)(nivel - 1);
}
static void restart(void)
{
    int i;
    for (i = 0; i < NPLAT; i++) plats[i] = mapas[mapa][i];
    for (i = 0; i < ORBS; i++) { orb[i][0] = orbs_mapa[mapa][i][0]; orb[i][1] = orbs_mapa[mapa][i][1]; orb_wait[i] = 0; }
    for (i = 0; i < 4; i++) { respawn(i); score[i] = 0; }
    for (i = 0; i < DROPS; i++) drop[i].life = 0;
    for (i = 0; i < 8; i++) fx[i].life = wave[i].life = 0;
    clock_left = 150;
    for (i = 0; i < 4; i++) ko[i].t = 0;
    for (i = 0; i < NPART; i++) part[i].life = 0;
    for (i = 0; i < NMANCHA; i++) mancha[i].life = 0;
    hitstop = shake = 0;
}
static void hurt(int me, int i, int damage, float vx, float vy)
{
    int liquido = i == 2 ? P_OLEO : P_SANGUE;         /* o robo solta oleo */
    float dir = vx >= 0 ? 1.0f : -1.0f, peso;
    int total;
    if (trans[i] > 0) return;                   /* transformando: sem dano */
    if (guard[i]) {
        f[i].health = f[i].health > 2 ? f[i].health - 2 : 1;
        f[i].velocity_x = dir*4.0f;                    /* defesa: so arrasta */
        burst(f[i].x, f[i].y + 1.3f);
        jorro(f[i].x - dir*0.5f, f[i].y + 1.4f, P_FAISCA, 10, -dir, 7.0f);
        hitstop = 0.04f;
        return;
    }
    total = damage + 5*f[me].evolution;
    f[i].health -= total;
    burst(f[i].x, f[i].y + 1.3f);
    spill(f[i].x, f[i].y);
    jorro(f[i].x, f[i].y + 1.6f, liquido, 6 + total/2, dir, 7.0f);
    peso = 1.0f + (100 - (f[i].health > 0 ? f[i].health : 0))/220.0f;   /* menos vida: voa mais longe */
    stun[i] = 0.22f + total*0.008f*peso;
    flash[i] = 0.10f;
    hitstop = total >= 18 ? 0.11f : 0.06f;
    shake = total >= 18 ? 0.30f : 0.16f;
    dsh[i] = upk[i] = dive[i] = atk[i] = 0;
    f[i].velocity_x = vx*peso*(mapa == 0 ? 1.0f : 0.6f);   /* mapas com buraco: voa menos */
    f[i].velocity_z = 0;
    f[i].velocity_y = vy*(0.75f + 0.25f*peso);
    f[i].grounded = 0;
    f[i].jump_count = 1;                          /* sobra um pulo para voltar */
    if (total >= 18 || peso > 1.3f) { tumb[i] = stun[i] + 0.15f; spin[i] = 0; }
    if (f[i].health <= 0) {
        score[me]++;
        jorro(f[i].x, f[i].y + 1.5f, liquido, 36, dir*0.4f, 11.0f);
        hitstop = 0.18f; shake = 0.45f;
        knockout(i);
    }
}
static void strike(int me, float range, int damage, int front)
{
    int i;
    for (i = 0; i < 4; i++) {
        float dx = f[i].x - f[me].x, dz = f[i].z - f[me].z, d = sqrtf(dx*dx + dz*dz);
        if (i == me || d > range || fabsf(f[i].y - f[me].y) > 1.8f) continue;
        if (front && d > 0.4f && dx*sinf(yaw[me]) + dz*cosf(yaw[me]) < 0) continue;
        hurt(me, i, damage, dx >= 0 ? 6 : -6, 6);
    }
}
/* golpes em movimento: acerta cada alvo uma unica vez por golpe */
static void sweep(int me, float range, float ylo, float yhi, int damage, float vy)
{
    int i;
    for (i = 0; i < 4; i++) {
        float dx = f[i].x - f[me].x, dy = f[i].y - f[me].y;
        if (i == me || (hitmask[me] & (1 << i)) || trans[i] > 0) continue;
        if (fabsf(dx) > range || fabsf(f[i].z - f[me].z) > 1.5f || dy < ylo || dy > yhi) continue;
        hitmask[me] |= 1 << i;
        hurt(me, i, damage, dx >= 0 ? 5 : -5, vy);
    }
}
static void cast_bats(int me)
{
    onda[me].dir = sinf(yaw[me]) > 0 ? 1.0f : -1.0f;       /* para onde o boneco olha */
    onda[me].x = f[me].x + onda[me].dir*0.8f;
    onda[me].y = f[me].y + 1.2f;
    onda[me].life = BAT_TIME; onda[me].mask = 0;
    burst(onda[me].x, onda[me].y);
}
static void wave_update(int me, float dt)
{
    int i;
    float old = onda[me].x, lo, hi;
    if (onda[me].life <= 0) return;
    onda[me].life -= dt;
    onda[me].x += onda[me].dir*BAT_SPEED*dt;
    lo = (old < onda[me].x ? old : onda[me].x) - 1.2f;
    hi = (old < onda[me].x ? onda[me].x : old) + 1.2f;
    for (i = 0; i < 4; i++) {
        if (i == me || (onda[me].mask & (1 << i)) || trans[i] > 0) continue;
        if (f[i].x < lo || f[i].x > hi || fabsf(f[i].y + 1.2f - onda[me].y) > 2.0f || fabsf(f[i].z) > 2.0f) continue;
        onda[me].mask |= 1 << i;
        hurt(me, i, 25, onda[me].dir*11.0f, 8.0f);
    }
}
static int ground_at(float x, float z, float y)
{
    int i;
    for (i = 0; i < NPLAT; i++)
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
static void letreiro_ko(int quem)
{
    static const unsigned short L[2] = {055655, 075557};      /* K, O */
    float p = ko[quem].t > KO_TIME - 0.15f ? 11.0f : 8.0f;    /* entra maior */
    float sx = gs->Width*0.5f, sy = gs->Height*0.5f, x0, y0;
    int sz, k, i, passo;
    project(v(ko[quem].x, ko[quem].y, 0), &sx, &sy, &sz);
    x0 = sx - 3.5f*p; y0 = sy - 2.5f*p;
    if (x0 < 8) x0 = 8;                                       /* caiu fora: fica na borda */
    if (x0 > gs->Width - 7*p - 13) x0 = gs->Width - 7*p - 13;
    if (y0 < 62) y0 = 62;
    if (y0 > gs->Height - 74 - 5*p) y0 = gs->Height - 74 - 5*p;
    for (passo = 0; passo < 2; passo++) {
        float d = passo ? 0.0f : 4.0f;
        u64 c = passo ? RGB(cor[quem][0], cor[quem][1], cor[quem][2]) : RGB(20,8,12);
        for (k = 0; k < 2; k++)
            for (i = 0; i < 15; i++)
                if (L[k] & (1 << (14 - i)))
                    box2(x0 + d + k*4*p + (i%3)*p, y0 + d + (i/3)*p, p, p, c);
    }
}
static void menu(void)
{
    static const char *nome[3] = {"FACIL", "NORMAL", "DIFICIL"};
    static const char *ajuda[9] = {"X BATE", "CIMA E X SOBE", "NO AR BAIXO E X", "TRIANGULO PULA", "QUADRADO DASH",
                                   "BOLA MORCEGOS", "R1 SUPER", "L1 DEFESA", "X VOLTA"};
    static const char *op[5] = {"CONTINUAR", "REINICIAR", "DIFICULDADE", "MAPA", "CONTROLES"};
    int i;
    box2(150, 80, 340, 270, RGB(150,60,220));
    box2(154, 84, 332, 262, RGB(18,10,32));
    if (help) {
        for (i = 0; i < 9; i++) text(180, 94 + i*28, ajuda[i], RGB(255,255,255));
        return;
    }
    text(272, 102, "PAUSA", RGB(255,200,40));
    for (i = 0; i < 5; i++)
        text(210, 138 + i*36, op[i], i == item ? RGB(255,200,40) : RGB(170,160,190));
    box2(184, 142 + item*36, 12, 12, RGB(255,200,40));
    text(170, 320, nome[dif], RGB(120,200,255));
    text(312, 320, mapa == 0 ? "FAROESTE" : mapa == 1 ? "CACHOEIRA" : "TEMPESTADE", RGB(255,160,90));
}

/* posicao, giro, pose do braco e luz de cada lutador */
/* angulo do braco na pazada: k vai de 0 a 1. Levanta, desce com tudo, segura e volta */
static float pazada(float k)
{
    if (k < 0.30f) { float u = k/0.30f; return -0.5f - 2.4f*u*(2-u); }
    if (k < 0.48f) { float u = (k-0.30f)/0.18f; return -2.9f + 3.55f*u*u; }
    if (k < 0.72f) return 0.65f;
    return 0.65f - 1.15f*(k-0.72f)/0.28f;
}
static void set_pose(int i)
{
    float yw = yaw[i], lift = 0;
    if (trans[i] > 0) {
        float k = 1 - trans[i]/TRANS;
        lift = 0.8f*sinf(k*3.1416f); yw += k*k*12.5664f;     /* sobe girando */
        arm_pose = -2.6f; use_pose = 1;
    }
    if (atk[i] > 0 && trans[i] <= 0) {
        float k = 1 - atk[i];
        arm_pose = pazada(k); use_pose = 1;
    }
    if (upk[i] > 0)  { arm_pose = -1.7f; use_pose = 1; }
    if (dive[i] > 0) { arm_pose = 1.35f; use_pose = 1; }
    if (spc[i] > 1.6f) { arm_pose = -1.0f; use_pose = 1; }
    org = v(f[i].x, f[i].y + lift, f[i].z);
    if (atk[i] > 0) {                            /* corpo avanca no golpe */
        float k = 1 - atk[i];
        if (k > 0.30f) org.x += (sinf(yw) > 0 ? 0.45f : -0.45f) * sinf((k-0.30f)/0.70f*3.1416f);
    }
    yc = cosf(yw); ys = sinf(yw);
    {
        float ang = -f[i].velocity_x*0.02f, h = 1.0f;
        if (ang > 0.14f) ang = 0.14f;
        if (ang < -0.14f) ang = -0.14f;
        if (tumb[i] > 0) ang = spin[i];
        else if (stun[i] > 0) ang = f[i].velocity_x > 0 ? -0.45f : 0.45f;      /* tombo para tras */
        if (!f[i].grounded) h += fabsf(f[i].velocity_y)*0.006f;
        else if (fabsf(f[i].velocity_x) < 0.5f) h += 0.018f*sinf(t*3.0f + i);  /* respira */
        else org.y += fabsf(sinf(t*11))*0.09f;                                 /* gingado */
        if (land[i] > 0) h = 1.0f - 0.26f*land[i]/0.18f;
        if (h > 1.14f) h = 1.14f;
        pl_c = cosf(ang); pl_s = sinf(ang); pl_h = h; pl_w = 1.0f + (1.0f - h)*0.7f;
        if (stun[i] > 0 && trans[i] <= 0) { arm_pose = -2.3f; use_pose = 1; }
    }
    team = RGB(cor[i][0],cor[i][1],cor[i][2]);
    if (f[i].evolution == EVOLUTION_THREE)    { rim_r = 120; rim_g = 90; rim_b = 10; }
    else if (f[i].evolution == EVOLUTION_TWO) { rim_r = 130; rim_g = 10; rim_b = 30; }
    else                                      { rim_r = 40;  rim_g = 60; rim_b = 110; }
}
static void draw_ghost(int i, float x, float y, float z, u64 col)
{
    set_pose(i);
    org.x += x - f[i].x; org.y += y - f[i].y; org.z += z;
    ghost = col;
    draw_char(i, 1.0f, atk[i] > 0 ? sinf(atk[i] * 3.1416f) : 0);
    ghost = 0; use_pose = 0;
}
/* rastro: silhuetas, fita de luz e linhas de velocidade */
static void draw_dash(int i)
{
    int e = f[i].evolution, k;
    int r = e ? 255 : 150, g = e == 2 ? 190 : e == 1 ? 40 : 80, b = e == 2 ? 30 : e == 1 ? 70 : 255;
    float dx = f[i].x - trail[i][3].x, dy = f[i].y - trail[i][3].y, l = sqrtf(dx*dx + dy*dy);
    draw_ghost(i, trail[i][3].x, trail[i][3].y, 0.15f, GLOW(r,g,b,0x24));
    if (!lod) draw_ghost(i, trail[i][6].x, trail[i][6].y, 0.3f, GLOW(r,g,b,0x12));
    for (k = 0; k < TRAIL-1; k++) {
        float w = 0.75f*(TRAIL-k)/TRAIL;
        beam(trail[i][k].x, trail[i][k].y+1.4f, trail[i][k+1].x, trail[i][k+1].y+1.4f, 0.4f, w,
             GLOW(r,g,b,0x60 - k*11), GLOW(r,g,b,0));
    }
    if (l > 0.05f) {
        dx /= l; dy /= l;
        for (k = 0; k < 7; k++) {
            float off = (k-3)*0.38f, back = 0.6f + fmodf(t*14 + k*0.7f, 1.6f);
            float x = f[i].x - dx*back - dy*off, y = f[i].y + 1.4f - dy*back + dx*off;
            beam(x, y, x - dx*1.8f, y - dy*1.8f, -0.6f, 0.045f, GLOW(255,255,255,0x60), GLOW(r,g,b,0));
        }
    }
    if (upk[i] > 0 || dive[i] > 0) {                  /* ponta de energia na pa */
        float sgn = upk[i] > 0 ? 1.0f : -1.0f, yb = f[i].y + (upk[i] > 0 ? 2.6f : 0.4f);
        disc(f[i].x, yb, -0.8f, 1.1f, 0.6f, GLOW(255,255,220,0x70), GLOW(r,g,b,0));
        for (k = -1; k <= 1; k++)
            beam(f[i].x + k*0.8f, yb - sgn*0.7f, f[i].x, yb + sgn*1.0f, -0.75f, 0.22f, GLOW(r,g,b,0x50), GLOW(255,255,255,0x70));
    }
}
/* animacao de transformacao */
static void draw_transform(int i)
{
    float k = 1 - trans[i]/TRANS, x = f[i].x, y = f[i].y, peak = 1 - fabsf(k - 0.55f)*2.2f;
    int gold = f[i].evolution == EVOLUTION_THREE || (f[i].evolution == EVOLUTION_TWO && k < 0.55f);
    int r = 255, g = gold ? 200 : 40, b = gold ? 50 : 70, j;
    if (peak < 0) peak = 0;
    draw_ghost(i, x, y, -0.05f, GLOW(r, gold?220:90, gold?110:110, (int)(0x0a + 0x30*peak)));
    /* coluna de luz */
    for (j = -1; j <= 1; j += 2) {
        u64 mid = GLOW(r,g,b,(int)(0x20 + 0x50*peak)), edge = GLOW(r,g,b,0);
        float w = 0.5f + 1.1f*peak;
        gtri(v(x,y,0.55f), v(x+j*w,y,0.55f), v(x,y+8,0.55f), mid, edge, mid);
        gtri(v(x+j*w,y,0.55f), v(x+j*w,y+8,0.55f), v(x,y+8,0.55f), edge, edge, mid);
    }
    for (j = 0; j < 24; j++) {                        /* energia sendo puxada */
        float p = fmodf(k*3 + j*0.137f, 1.0f), a = j*0.83f + k*5, d = 3.2f*(1-p) + 0.3f;
        float px = x + d*cosf(a), py = y + 1.6f + d*sinf(a);
        beam(px, py, px + 0.6f*cosf(a), py + 0.6f*sinf(a), -0.7f, 0.07f, GLOW(255,255,210,(int)(0x70*p)), GLOW(r,g,b,0));
    }
    for (j = 0; j < 3; j++) {                         /* aneis subindo */
        float p = fmodf(k*2.2f + j*0.333f, 1.0f);
        ring(x, y + p*3.6f, -0.3f, 1.4f-0.5f*p, 0.35f, 0.75f, GLOW(r,g,b,(int)(0x70*(1-p))), GLOW(r,g,b,0));
    }
    for (j = 0; j < 4; j++) bolt(x + (j-1.5f)*0.6f, y + 0.2f, 2.8f, -0.8f, j, GLOW(255,255,220,(int)(0x30 + 0x50*peak)));
    if (peak > 0.4f) disc(x, y+1.6f, -0.9f, 4*peak, 4*peak, GLOW(255,255,240,(int)(0x70*(peak-0.4f))), GLOW(r,g,b,0));
}

/* contador de ciclos do processador (294,912 MHz) */
static u32 ciclos(void)
{
    u32 c;
    __asm__ volatile("mfc0 %0, $9" : "=r"(c));
    return c;
}
#define HZ 294912000.0f
static void pad_init(void)
{
    SifLoadModule("rom0:SIO2MAN", 0, NULL);
    SifLoadModule("rom0:PADMAN", 0, NULL);
    padInit(0);
    padPortOpen(0, 0, pad_buffer);
}

static void video_init(void)
{
    gs = gsKit_init_global_custom(4 * 1024 * 1024, 256 * 1024);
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
    u16 guardado = 0;                 /* botoes apertados durante a pausa do impacto */
    
    float dt = 1.0f / 60.0f, fps = 60.0f;
    u32 antes;
    int pesado = 0, leve = 0;

    SifInitRpc(0);
    pad_init();
    video_init();
    gsKit_set_clamp(gs, GS_CMODE_REPEAT);
    tex_init();
    tables();
    restart();
    antes = ciclos();

    while (1) {
        u32 inicio = ciclos();
        dt = (inicio - antes) / HZ;          /* tempo real: queda de FPS nao deixa em camera lenta */
        antes = inicio;
        if (dt < 1.0f/60.0f) dt = 1.0f/60.0f;
        if (dt > 1.0f/20.0f) dt = 1.0f/20.0f;
        fps += (1.0f/dt - fps) * 0.05f;
        u16 held = 0, hit = 0;
        float mx = 0, len;
        int up = 0, down = 0;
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
                up = pad.ljoy_v < 60; down = pad.ljoy_v > 196;
                
            }
        }
        if (held & PAD_LEFT) mx = -1;
        if (held & PAD_RIGHT) mx = 1;
        if (held & PAD_UP) up = 1;
        if (held & PAD_DOWN) down = 1;
                        if (hit & PAD_START) { paused = !paused; item = 0; help = 0; }
        else if (paused) {
            if (help) { if (hit & PAD_CROSS) help = 0; }
            else {
                if (hit & PAD_UP) item = (item + 4) % 5;
                if (hit & PAD_DOWN) item = (item + 1) % 5;
                if (hit & PAD_CROSS) {
                    if (item == 0) paused = 0;
                    if (item == 1) { restart(); paused = 0; }
                    if (item == 2) dif = (dif + 1) % 3;
                    if (item == 3) { mapa = (mapa + 1) % 3; restart(); }
                    if (item == 4) help = 1;
                }
            }
            hit = 0;
        }
        if (hitstop > 0 && !paused) { hitstop -= dt; guardado |= hit; hit = 0; }   /* pausa do impacto */
        else if (!paused) { hit |= guardado; guardado = 0; }
        for (i = 0; i < 4 && clock_left > 0 && !paused && hitstop <= 0; i++) {
            Fighter *p = &f[i];
            float ax = mx, az = 0;
            int jump = 0, a = 0, sp = 0, da = 0, au = 0, ad = 0;

            if (trans[i] > 0) { transform_update(i, dt); continue; }
            if (i == 0) {
                jump = hit & PAD_TRIANGLE; a = hit & PAD_CROSS;
                if (a && down && !p->grounded) { ad = 1; a = 0; }
                else if (a && up) { au = 1; a = 0; }
                sp = hit & PAD_CIRCLE; da = hit & PAD_SQUARE;
                guard[0] = (held & PAD_L1) && p->grounded;
                if (hit & PAD_R1) {
                    if (p->evolution == EVOLUTION_THREE) sp = 1;
                    else transform(i);
                }
                if (trans[i] > 0) continue;
            } else {                                /* adversarios: perseguem o mais perto */
                float best = 1000, dx = 0, dz = 0, dy = 0;
                for (j = 0; j < 4; j++) {
                    float d = fabsf(f[j].x-p->x) + fabsf(f[j].y-p->y) + fabsf(f[j].z-p->z);
                    if (j != i && d < best) { best = d; dx = f[j].x-p->x; dy = f[j].y-p->y; dz = f[j].z-p->z; }
                }
                ax = fabsf(dx) > 1.0f ? (dx > 0 ? 0.5f : -0.5f) : 0;
                az = 0; (void)dz;
                a = best < 1.6f && rand() % (70 - 28*dif) == 0;
                da = fabsf(dy) < 1.0f && fabsf(dx) > 1.5f && fabsf(dx) < 3.5f && rand() % (260 - 70*dif) == 0;
                guard[i] = dif && p->grounded && atk[0] > 0 && best < 2.2f && ((int)(t*2) + i) % (4 - dif) == 0;
                sp = p->evolution == EVOLUTION_THREE && p->energy >= 100 && best < 9 && fabsf(dy) < 1.5f && rand() % 60 == 0;
                if (a && dy > 1.0f && rand() % 2) { au = 1; a = 0; }
                if (!p->grounded && dy < -1.5f && fabsf(dx) < 1.2f && rand() % 12 == 0) ad = 1;
                transform(i);
                if (trans[i] > 0) continue;
                for (j = 0; j < ORBS; j++) {      /* busca bolinhas proximas */
                    float d = fabsf(orb[j][0]-p->x) + fabsf(orb[j][1]-p->y);
                    if (orb_wait[j] <= 0 && p->energy < 100 && d < best*0.8f) {
                        best = d; ax = orb[j][0] > p->x ? 0.5f : -0.5f; dy = orb[j][1] - p->y - 1;
                    }
                }
                jump = (p->grounded && ((dy > 1.5f && rand() % 30 == 0) ||
                        !ground_at(p->x + ax*1.5f, p->z, p->y))) ||
                       (!p->grounded && p->velocity_y < -3 && !ground_at(p->x, p->z, p->y)) ||
                       (!p->grounded && dy > 0.8f && p->velocity_y < 2 && p->jump_count < 2);
            }
            if (i != 0 && !p->grounded && !ground_at(p->x, p->z, p->y)) {     /* no vazio: volta */
                float perto = 1000;
                for (j = 0; j < NPLAT; j++) if (plats[j].x0 < plats[j].x1) {
                    float alvo = p->x < plats[j].x0 ? plats[j].x0 + 0.6f : plats[j].x1 - 0.6f;
                    float d = fabsf(alvo - p->x) + (plats[j].y > p->y ? (plats[j].y - p->y)*2.0f : 0);
                    if (d < perto) { perto = d; ax = alvo > p->x ? 1.0f : -1.0f; }
                }
                jump = p->velocity_y < -2.0f && p->jump_count < 2;
            }
            len = sqrtf(ax*ax + az*az);
            if (len > 1) { ax /= len; az /= len; len = 1; }
            if (guard[i]) { ax = 0; jump = a = sp = da = au = ad = 0; }
            if (stun[i] > 0) {
                stun[i] -= dt;
                if (p->grounded) p->velocity_x -= p->velocity_x * 5.0f * dt;   /* atrito: vai parando */
            }
            else {
                if (ax != 0) yaw[i] = ax > 0 ? 2.1f : -2.1f;
                
                if (dive[i] <= 0) {                      /* acelera e freia, sem parar seco */
                    float passo = (p->grounded ? 65.0f : 55.0f)*dt, falta = ax*6.0f - p->velocity_x;
                    p->velocity_x += falta > passo ? passo : falta < -passo ? -passo : falta;
                    p->velocity_z = az * 5.0f;
                }
                if (au && air_up[i]) a = 1;                  /* ja usou: golpe normal */
                if (au && !air_up[i] && dive[i] <= 0) {          /* cima + X */
                    air_up[i] = 1; upk[i] = 0.35f; hitmask[i] = 0; dsh[i] = atk[i] = 0;
                    p->velocity_y = 17.0f; p->grounded = 0; jump = 0; shock(p->x, p->y);
                }
                if (ad && dive[i] <= 0) {                        /* no ar: baixo + X */
                    dive[i] = 1; hitmask[i] = 0; upk[i] = dsh[i] = atk[i] = 0;
                    p->velocity_x = sinf(yaw[i]) > 0 ? 8.0f : -8.0f; p->velocity_y = -22.0f; jump = 0;
                }
                if (dive[i] > 0) jump = a = da = 0;
                if (jump && (p->grounded || p->jump_count < 2)) {
                    int chao = p->grounded || (air[i] < 0.12f && p->jump_count == 0);   /* tolerancia na beirada */
                    p->jump_count = chao ? 1 : 2;
                    if (!chao) jorro(p->x, p->y, P_POEIRA, 5, 0, 1.0f);
                    p->velocity_y = 12.0f;
                }
                if (a && atk[i] <= 0) atk[i] = 1;             /* o dano sai quando a pa desce */
                if (sp && p->evolution == EVOLUTION_THREE && spc[i] <= 0 && p->energy >= 100) { p->energy = 0; spc[i] = 2.0f; cast_bats(i); }
                if (da && dsh[i] <= 0 && dcd[i] <= 0 && upk[i] <= 0 && dive[i] <= 0) { dsh[i] = 0.2f; dcd[i] = DASH_WAIT; hitmask[i] = 0; shock(p->x, p->y); }
                if (dsh[i] > 0) {
                    p->velocity_x = sinf(yaw[i]) * 18.0f; p->velocity_z = 0;
                    dsh[i] -= dt;
                    if (dsh[i] <= 0) p->velocity_x = sinf(yaw[i]) * 6.0f;
                }
                if (i == 0 && !(held & PAD_TRIANGLE) && !p->grounded && p->jump_count > 0 &&
                    p->velocity_y > 4.0f && upk[i] <= 0)
                    p->velocity_y -= 30.0f * dt;              /* toque curto = pulo baixo */
            }
            {
                float queda = p->velocity_y, antes_x = p->x + p->velocity_x*dt;
                int no_chao = p->grounded;
                fighter_update(p, dt);
                if (stun[i] > 0 && antes_x != p->x && fabsf(p->velocity_x) > 4.0f) {   /* bate na cerca */
                    p->velocity_x *= -0.55f; shake = 0.15f;
                    jorro(p->x, p->y + 1.0f, P_POEIRA, 8, p->velocity_x > 0 ? 1.0f : -1.0f, 3.0f);
                }
                if (!no_chao && p->grounded && queda < -8.0f) {          /* aterrissagem */
                    land[i] = 0.18f;
                    jorro(p->x, p->y + 0.1f, P_POEIRA, 6, -1.0f, 2.5f);
                    jorro(p->x, p->y + 0.1f, P_POEIRA, 6, 1.0f, 2.5f);
                    if (stun[i] > 0 && queda < -10.0f) {                 /* quica no chao */
                        p->velocity_y = -queda*0.42f; p->grounded = 0; stun[i] += 0.12f; shake = 0.15f;
                    }
                }
                if (p->y < -3.5f && p->velocity_y < 0 && !ground_at(p->x, p->z, p->y)) {   /* impulso de volta */
                    float perto = 1000, volta = 0;
                    for (j = 0; j < NPLAT; j++) if (plats[j].x0 < plats[j].x1) {
                        float alvo = p->x < plats[j].x0 ? plats[j].x0 + 0.8f : p->x > plats[j].x1 ? plats[j].x1 - 0.8f : p->x;
                        if (fabsf(alvo - p->x) < perto) { perto = fabsf(alvo - p->x); volta = alvo - p->x; }
                    }
                    p->velocity_y = 21.0f; p->velocity_x = volta > 0 ? 6.0f : -6.0f;
                    p->jump_count = 1; stun[i] = tumb[i] = dive[i] = 0;
                    shock(p->x, -3.5f); burst(p->x, -3.5f);
                }
                air[i] = p->grounded ? 0 : air[i] + dt;
                if (p->grounded && stun[i] <= 0 && fabsf(p->velocity_x) > 4.0f && (passo_t[i] -= dt) <= 0) {
                    passo_t[i] = 0.16f;
                    jorro(p->x, p->y + 0.1f, P_POEIRA, 2, p->velocity_x > 0 ? -1.0f : 1.0f, 1.5f);
                }
                if (tumb[i] > 0) {                                       /* rodopio ao voar */
                    tumb[i] -= dt; spin[i] += (p->velocity_x > 0 ? -11.0f : 11.0f)*dt;
                    if (p->grounded) tumb[i] = 0;
                }
                if (land[i] > 0) land[i] -= dt;
            }
            if (dsh[i] <= 0 && dcd[i] > 0) dcd[i] -= dt;   /* conta depois que o dash acaba */
            if (p->grounded && upk[i] <= 0) air_up[i] = 0;
            if (dsh[i] > 0) sweep(i, 1.4f, -1.5f, 1.5f, 8, 6.0f);
            if (upk[i] > 0) {
                upk[i] -= dt;
                sweep(i, 1.5f, -0.4f, 3.0f, 14, 13.0f);
            }
            if (dive[i] > 0) {
                sweep(i, 1.4f, -2.4f, 1.0f, 18, 7.0f);
                if (p->grounded) {                       /* impacto da pa no chao */
                    dive[i] = 0; p->velocity_x = 0;
                    shock(p->x, p->y); burst(p->x, p->y + 0.3f);
                    sweep(i, 2.3f, -0.5f, 0.8f, 10, 9.0f);
                } else if (p->y < -1.0f && !ground_at(p->x, p->z, p->y)) {
                    dive[i] = 0; p->velocity_y = 0; p->jump_count = 1;   /* salva da queda */
                }
            }
            for (j = TRAIL-1; j > 0; j--) trail[i][j] = trail[i][j-1];
            trail[i][0].x = p->x; trail[i][0].y = p->y;
            for (j = 0; j < ORBS; j++)
                if (orb_wait[j] <= 0 && fabsf(orb[j][0]-p->x) < 0.8f && fabsf(orb[j][1]-p->y-0.9f) < 1.2f) {
                    int g = p->evolution == EVOLUTION_THREE ? 50 : 25;
                    p->energy = p->energy + g > 100 ? 100 : p->energy + g;
                    orb_wait[j] = 6; burst(orb[j][0], orb[j][1]);
                }
            if (p->y < -8.0f) { if (score[i] > 0) score[i]--; knockout(i); }
            if (atk[i] > 0) {
                float antes_k = 1 - atk[i];
                atk[i] -= dt * 2.6f;
                if (antes_k < 0.45f && 1 - atk[i] >= 0.45f) {        /* impacto */
                    float px = p->x + (sinf(yaw[i]) > 0 ? 1.9f : -1.9f);
                    strike(i, 2.3f, 10, 1);
                    if (p->grounded) { shock(px, p->y); burst(px, p->y + 0.25f); }
                }
            }
            if (spc[i] > 0) spc[i] -= dt;
            wave_update(i, dt);
        }
        if (clock_left > 0 && !paused) clock_left -= dt;
        if (clock_left < 0) clock_left = 0;
        if (!paused) t += dt;
        {   /* enquadra todos os lutadores */
            float x0 = f[0].x, x1 = f[0].x, y0 = f[0].y, y1 = f[0].y, d, dv, cx, cy;
            for (i = 1; i < 4; i++) {
                if (f[i].y < -3.0f) continue;          /* caindo do mapa */
                if (f[i].x < x0) x0 = f[i].x;
                if (f[i].x > x1) x1 = f[i].x;
                if (f[i].y < y0) y0 = f[i].y;
                if (f[i].y > y1) y1 = f[i].y;
            }
            d = ((x1-x0)*0.5f + 3.0f) / 0.47f;
            dv = ((y1-y0)*0.5f + 3.5f) / 0.34f;
            if (dv > d) d = dv;
            if (d < 26.0f) d = 26.0f;
            if (d > 52.0f) d = 52.0f;
            cx = (x0+x1)*0.5f;
            cy = (y0+y1)*0.5f;
            if (cy < 0) cy = 0;
            cy += 1.5f;
            cam_d += (d - cam_d) * 0.05f;
            cam_x += (cx - cam_x) * 0.08f;
            cam_h += (cy + 0.255f*cam_d - cam_h) * 0.08f;
        }

        for (j = 0; j < ORBS; j++) if (orb_wait[j] > 0 && !paused) orb_wait[j] -= dt;
        for (j = 0; j < DROPS && !paused && clock_left > 0; j++) if (drop[j].life > 0) {
            float old = drop[j].y;
            int k;
            drop[j].life -= dt;
            drop[j].vy -= 18.0f * dt;
            drop[j].x += drop[j].vx * dt;
            drop[j].y += drop[j].vy * dt;
            for (k = 0; k < NPLAT; k++)             /* pousa na plataforma */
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
        if (shake > 0 && !paused) {
            shake -= dt;
            shk_x = sorte(-1, 1)*shake*26.0f; shk_y = sorte(-1, 1)*shake*20.0f;
        } else shk_x = shk_y = 0;
        if (!paused && hitstop <= 0) {
            particulas_update(dt);
        }
        for (i = 0; i < 4 && !paused; i++) if (flash[i] > 0) flash[i] -= dt;
        draw_map();
        desenha_manchas();
        for (i = 0; i < 4; i++) {
            gs->PrimAlphaEnable = GS_SETTING_ON;
            gsKit_set_primalpha(gs, GS_SETREG_ALPHA(0, 1, 0, 1, 0), 0);    /* sombra transparente */
            shadow(&f[i]);
            gsKit_set_primalpha(gs, GS_SETREG_ALPHA(0, 2, 0, 1, 0), 0);    /* volta ao brilho */
            gs->PrimAlphaEnable = GS_SETTING_OFF;
            set_pose(i);
            for (ink = lod ? 0 : 1; ink >= 0; ink--) {   /* quadro pesado: sem contorno */
                if (!ink && flash[i] > 0) ghost = RGB(255,236,214);       /* clarao do golpe */
                draw_char(i, stun[i] <= 0 && fabsf(f[i].velocity_x) > 0.5f,
                          atk[i] > 0 ? sinf(atk[i] * 3.1416f) : 0);
            }
            ink = 0; ghost = 0;
            use_pose = 0;
        }
        desenha_particulas();
        gs->PrimAlphaEnable = GS_SETTING_ON;
        for (i = 0; i < 3 && mapa == 1; i++)      /* raios de luz */
            gtri(v(-9+i*7,14,6), v(-13+i*7,-6,6), v(-9.5f+i*7,-6,6), GLOW(180,220,255,0x28), GLOW(180,220,255,0), GLOW(180,220,255,0));
        for (j = 0; j < ORBS; j++) if (orb_wait[j] <= 0) {
            float y = orb[j][1] + 0.18f*sinf(t*3 + j), p = 0.55f + 0.08f*sinf(t*8 + j);
            disc(orb[j][0], y, -0.3f, p, p, GLOW(40,150,255,0x80), GLOW(20,60,255,0));
            disc(orb[j][0], y, -0.4f, 0.22f, 0.22f, GLOW(255,255,255,0x80), GLOW(60,180,255,0x60));
        }
        for (i = 0; i < 4; i++) {
            org = v(f[i].x, f[i].y, f[i].z);
            if (f[i].evolution) draw_aura(&f[i]);
            if (i == 0 && f[i].evolution == EVOLUTION_TWO) forma2(&f[0]);
            if (dsh[i] > 0 || upk[i] > 0 || dive[i] > 0) draw_dash(i);
            if (trans[i] > 0) draw_transform(i);
            if (atk[i] > 0) slash(&f[i], sinf(yaw[i]) > 0 ? 1 : -1, atk[i]);
            if (onda[i].life > 0) bat_wave(onda[i].x, onda[i].y, onda[i].dir, 1 - onda[i].life/BAT_TIME);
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
        for (j = 0; j < 8; j++) if (wave[j].life > 0) {
            float k = 1 - wave[j].life/0.45f;
            int al = (int)(0x78*(1-k));
            ring(wave[j].x, wave[j].y+0.1f, -0.5f, 0.4f+3*k, 0.12f+0.7f*k, 0.7f, GLOW(255,235,190,al), GLOW(255,150,60,0));
            for (i = 0; i < 6; i++)                   /* poeira */
                disc(wave[j].x + (i-2.5f)*(0.2f+0.8f*k), wave[j].y+0.15f+0.5f*k*(1+(i&1)), -0.6f,
                     0.12f+0.2f*k, 0.12f+0.2f*k, GLOW(180,170,200,al/2), GLOW(120,110,150,0));
            if (!paused) wave[j].life -= dt;
        }
        gs->PrimAlphaEnable = GS_SETTING_OFF;
        hud();
        marcadores();
        for (i = 0; i < 4 && !paused; i++)
            if (ko[i].t > 0) { letreiro_ko(i); ko[i].t -= dt; }
        if (paused) menu();
        { int n = (int)(fps + 0.5f); digit(8, 8, n/10 % 10); digit(24, 8, n % 10); }   /* FPS */
        {   /* quadro pesado: menos detalhe; folga por 4 s: detalhe volta */
            float uso = (ciclos() - inicio) / HZ;
            if (uso > 0.0125f || dt > 0.025f) { pesado++; leve = 0; }
            else { pesado = 0; if (uso < 0.007f) leve++; else leve = 0; }
            if (pesado >= 3) lod = 1;
            if (leve > 240) lod = 0;
        }
        gsKit_queue_exec(gs);
        gsKit_sync_flip(gs);
    }
    return 0;
}
