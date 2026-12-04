/* Wheelie Up — visual effects: particles and screen shake (render-side only). */
#ifndef WHEELIEUP_FX_H
#define WHEELIEUP_FX_H

#include "art.h"

#define MAX_PARTICLES 600

enum { PK_DUST, PK_SPARK, PK_TRAIL };

typedef struct {
    float x, y, vx, vy;         /* world px, px per second */
    float life, max_life, size, gravity;
    Uint8 r, g, b;
    int kind;
} Particle;

typedef struct {
    Particle p[MAX_PARTICLES];
    int n;
    float shake;                /* seconds of shake left */
    float shake_px;
    uint32_t rng;
} Fx;

void fx_clear(Fx *fx);
void fx_dust(Fx *fx, double x, double y, int count, double drift);
void fx_wall_puff(Fx *fx, double x, double y, int dir);
void fx_sparks(Fx *fx, double x, double y, int count, int tier);
void fx_trail(Fx *fx, double x, double y);
void fx_shake(Fx *fx, float seconds, float px);
void fx_update(Fx *fx, double dt);
void fx_draw(SDL_Renderer *r, const Fx *fx, const Art *a, double cam);
void fx_offset(const Fx *fx, double time, float *dx, float *dy);

#endif
