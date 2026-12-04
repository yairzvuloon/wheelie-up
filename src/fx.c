#include "fx.h"

#include <math.h>
#include <string.h>

static float frand(Fx *fx) {
    uint32_t x = fx->rng ? fx->rng : 0x1234567u;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    fx->rng = x;
    return (x >> 8) * (1.0f / 16777216.0f);
}

static float frange(Fx *fx, float lo, float hi) { return lo + (hi - lo) * frand(fx); }

static Particle *spawn(Fx *fx) {
    if (fx->n >= MAX_PARTICLES) return NULL;
    Particle *p = &fx->p[fx->n++];
    memset(p, 0, sizeof *p);
    return p;
}

void fx_clear(Fx *fx) {
    uint32_t rng = fx->rng;
    memset(fx, 0, sizeof *fx);
    fx->rng = rng ? rng : 0x9e3779b9u;
}

void fx_dust(Fx *fx, double x, double y, int count, double drift) {
    for (int i = 0; i < count; i++) {
        Particle *p = spawn(fx);
        if (!p) return;
        p->kind = PK_DUST;
        p->x = (float)x + frange(fx, -12, 12);
        p->y = (float)y - frange(fx, 0, 4);
        p->vx = (float)drift * 20 + frange(fx, -70, 70);
        p->vy = frange(fx, -60, -15);
        p->gravity = 60;
        p->max_life = p->life = frange(fx, 0.25f, 0.5f);
        p->size = frange(fx, 3, 6);
        p->r = 220; p->g = 214; p->b = 236;
    }
}

void fx_wall_puff(Fx *fx, double x, double y, int dir) {
    for (int i = 0; i < 8; i++) {
        Particle *p = spawn(fx);
        if (!p) return;
        p->kind = PK_DUST;
        p->x = (float)x;
        p->y = (float)y + frange(fx, -20, 0);
        p->vx = dir * frange(fx, 20, 110);
        p->vy = frange(fx, -50, 50);
        p->max_life = p->life = frange(fx, 0.2f, 0.4f);
        p->size = frange(fx, 2, 5);
        p->r = 200; p->g = 210; p->b = 255;
    }
}

void fx_sparks(Fx *fx, double x, double y, int count, int tier) {
    static const Uint8 cols[4][3] = {{255, 222, 120}, {255, 140, 120}, {132, 236, 196}, {170, 170, 255}};
    for (int i = 0; i < count; i++) {
        Particle *p = spawn(fx);
        if (!p) return;
        float a = frange(fx, 0, 6.2832f), sp = frange(fx, 80, 200 + tier * 40.0f);
        p->kind = PK_SPARK;
        p->x = (float)x;
        p->y = (float)y;
        p->vx = cosf(a) * sp;
        p->vy = sinf(a) * sp - 80;
        p->gravity = 220;
        p->max_life = p->life = frange(fx, 0.6f, 1.2f);
        p->size = frange(fx, 1.0f, 2.2f);
        const Uint8 *c = cols[i % 4];
        p->r = c[0]; p->g = c[1]; p->b = c[2];
    }
}

void fx_trail(Fx *fx, double x, double y) {
    Particle *p = spawn(fx);
    if (!p) return;
    p->kind = PK_TRAIL;
    p->x = (float)x + frange(fx, -6, 6);
    p->y = (float)y + frange(fx, -6, 6);
    p->max_life = p->life = 0.35f;
    p->size = frange(fx, 10, 16);
    p->r = 132; p->g = 236; p->b = 196;
}

void fx_shake(Fx *fx, float seconds, float px) {
    if (seconds > fx->shake) fx->shake = seconds;
    if (px > fx->shake_px || fx->shake <= 0) fx->shake_px = px;
}

void fx_update(Fx *fx, double dt) {
    float t = (float)dt;
    int w = 0;
    for (int i = 0; i < fx->n; i++) {
        Particle p = fx->p[i];
        p.life -= t;
        if (p.life <= 0) continue;
        p.vy += p.gravity * t;
        if (p.kind == PK_DUST) { p.vx *= 1 - 3 * t; p.vy *= 1 - 2 * t; }
        p.x += p.vx * t;
        p.y += p.vy * t;
        fx->p[w++] = p;
    }
    fx->n = w;
    if (fx->shake > 0) fx->shake -= t;
}

void fx_offset(const Fx *fx, double time, float *dx, float *dy) {
    if (fx->shake <= 0) { *dx = *dy = 0; return; }
    float k = fx->shake_px * (fx->shake > 0.3f ? 1.0f : fx->shake / 0.3f);
    *dx = k * (float)sin(time * 91.0);
    *dy = k * (float)cos(time * 77.0);
}

void fx_draw(SDL_Renderer *r, const Fx *fx, const Art *a, double cam) {
    for (int i = 0; i < fx->n; i++) {
        const Particle *p = &fx->p[i];
        float k = p->life / p->max_life, sy = (float)(p->y - cam);
        if (p->kind == PK_DUST) {
            SDL_SetRenderDrawColor(r, p->r, p->g, p->b, (Uint8)(170 * k));
            float s = p->size * (0.6f + 0.6f * (1 - k));
            SDL_FRect f = {p->x - s / 2, sy - s / 2, s, s};
            SDL_RenderFillRect(r, &f);
        } else {
            SDL_Texture *t = p->kind == PK_SPARK ? a->spark : a->glow;
            float s = p->kind == PK_SPARK ? 9 * p->size : p->size * k;
            SDL_SetTextureColorMod(t, p->r, p->g, p->b);
            SDL_SetTextureAlphaMod(t, (Uint8)(255 * (p->kind == PK_SPARK ? fminf(1, k * 1.5f) : k * 0.6f)));
            SDL_FRect d = {p->x - s / 2, sy - s / 2, s, s};
            SDL_RenderTexture(r, t, NULL, &d);
        }
    }
}
