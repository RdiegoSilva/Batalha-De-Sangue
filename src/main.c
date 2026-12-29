#include <stdio.h>
#include <debug.h>
#include <kernel.h>
#include <sifrpc.h>
#include <loadfile.h>
#include <libpad.h>
#include "game.h"

static char pad_buffer[256] __attribute__((aligned(64)));
static struct padButtonStatus pad_status;
static int pad_ready = 0;

void fighter_reset(Fighter *fighter)
{
    fighter->x = 0.0f;
    fighter->y = 0.0f;
    fighter->z = 0.0f;
    fighter->velocity_x = 0.0f;
    fighter->velocity_y = 0.0f;
    fighter->velocity_z = 0.0f;
    fighter->grounded = 1;
    fighter->facing = 1;
    fighter->health = 100;
    fighter->energy = 0;
    fighter->jump_count = 0;
    fighter->evolution = EVOLUTION_BASIC;
}

void fighter_update(Fighter *fighter, float delta_time)
{
    /* Base de gameplay: física, movimento e combate serão implementados aqui. */
    (void)fighter;
    (void)delta_time;
}

static void pad_init(void)
{
    padInit(0);
    padPortOpen(0, 0, pad_buffer);
    pad_ready = 1;
}

static int pad_read(void)
{
    int state;
    if (!pad_ready) return 0;
    state = padGetState(0, 0);
    if (state != PAD_STATE_STABLE && state != PAD_STATE_FINDCTP1) return 0;
    if (padRead(0, 0, &pad_status) == 0) return 0;
    return 1;
}

int main(int argc, char *argv[])
{
    Fighter chapolin;
    GameState game_state = GAME_TITLE;

    (void)argc;
    (void)argv;

    init_scr();
    SifInitRpc(0);
    pad_init();
    fighter_reset(&chapolin);

    scr_printf("CHAPOLIN COLORADO: ARENA DE COMBATE\n");
    scr_printf("Projeto inicial para PlayStation 2\n\n");
    scr_printf("Controle conectado: pressione START para iniciar.\n");
    scr_printf("X: pulo | Quadrado: marreta | Triangulo: corneta\n");
    scr_printf("R1: dash | L1: evolucao (prototipo)\n");

    while (1) {
        if (pad_read()) {
            if (!(pad_status.btns & PAD_START)) {
                game_state = GAME_FIGHT;
            }
            if (game_state == GAME_FIGHT) {
                if (!(pad_status.btns & PAD_CROSS) && chapolin.grounded) {
                    chapolin.grounded = 0;
                    chapolin.velocity_y = 5.0f;
                }
                if (!(pad_status.btns & PAD_L1)) {
                    chapolin.evolution = (Evolution)((chapolin.evolution + 1) % 3);
                }
            }
        }
        fighter_update(&chapolin, 1.0f / 60.0f);
        /* O loop gráfico, câmera, renderização 3D e colisões entram nas próximas etapas. */
    }

    return 0;
}
