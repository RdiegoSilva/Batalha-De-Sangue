#ifndef CHAPOLIN_GAME_H
#define CHAPOLIN_GAME_H

#include <tamtypes.h>

typedef enum {
    EVOLUTION_BASIC = 0,
    EVOLUTION_TWO   = 1,
    EVOLUTION_THREE = 2
} Evolution;

typedef enum {
    GAME_TITLE = 0,
    GAME_FIGHT,
    GAME_PAUSE
} GameState;

typedef struct {
    float x, y, z;
    float velocity_x, velocity_y, velocity_z;
    int grounded;
    int facing;
    int health;
    int energy;
    int jump_count;
    Evolution evolution;
} Fighter;

void fighter_reset(Fighter *fighter);
void fighter_update(Fighter *fighter, float delta_time);

#endif
