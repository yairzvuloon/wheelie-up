#include "save.h"

#include <SDL3/SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Saves from before the game was renamed (it used to be called Updraft) move over once. */
static void carry_over_old_saves(const char *dir) {
    static const char *files[] = {"scores.txt", "best.rep", "settings.txt"};
    const char *home = SDL_getenv("HOME");
    if (!home) return;
    for (int i = 0; i < 3; i++) {
        char from[1024], to[1024];
        snprintf(from, sizeof from, "%s/Library/Application Support/updraft/Updraft/%s", home, files[i]);
        snprintf(to, sizeof to, "%s%s", dir, files[i]);
        FILE *out = fopen(to, "rb");
        if (out) { fclose(out); continue; }               /* never overwrite newer saves */
        FILE *in = fopen(from, "rb");
        if (!in) continue;
        out = fopen(to, "wb");
        char buf[4096];
        size_t n;
        while (out && (n = fread(buf, 1, sizeof buf, in)) > 0) fwrite(buf, 1, n, out);
        if (out) fclose(out);
        fclose(in);
    }
}

char *save_path(const char *name) {
    char *dir = SDL_GetPrefPath("wheelieup", "Wheelie Up");
    if (!dir) return NULL;
    static bool carried;
    if (!carried) { carried = true; carry_over_old_saves(dir); }
    size_t n = strlen(dir) + strlen(name) + 1;
    char *path = malloc(n);
    if (path) snprintf(path, n, "%s%s", dir, name);
    SDL_free(dir);
    return path;
}

/* ---------------------------------------------------------------- high scores */

int scores_insert(Scores *s, ScoreEntry e) {
    if (e.score <= 0) return -1;
    int at = s->n;
    while (at > 0 && s->e[at - 1].score < e.score) at--;    /* ties: the older entry stays ahead */
    if (at >= MAX_SCORES) return -1;
    int last = s->n < MAX_SCORES ? s->n : MAX_SCORES - 1;
    memmove(&s->e[at + 1], &s->e[at], (size_t)(last - at) * sizeof e);
    s->e[at] = e;
    if (s->n < MAX_SCORES) s->n++;
    return at;
}

bool scores_load(Scores *s, const char *path) {
    memset(s, 0, sizeof *s);
    FILE *f = path ? fopen(path, "r") : NULL;
    if (!f) return false;
    char line[128];
    bool ok = fgets(line, sizeof line, f) && (strcmp(line, "WHEELIEUP-SCORES 1\n") == 0 ||
                                              strcmp(line, "UPDRAFT-SCORES 1\n") == 0);   /* the old name */
    while (ok && fgets(line, sizeof line, f)) {
        ScoreEntry e;
        long long when;
        if (sscanf(line, "%d %d %d %lld", &e.score, &e.floor, &e.combo, &when) != 4) continue;
        e.when = when;
        scores_insert(s, e);
    }
    fclose(f);
    return ok;
}

bool scores_save(const Scores *s, const char *path) {
    FILE *f = path ? fopen(path, "w") : NULL;
    if (!f) return false;
    fprintf(f, "WHEELIEUP-SCORES 1\n");
    for (int i = 0; i < s->n; i++)
        fprintf(f, "%d %d %d %lld\n", s->e[i].score, s->e[i].floor, s->e[i].combo, (long long)s->e[i].when);
    return fclose(f) == 0;
}

/* ---------------------------------------------------------------- settings */

bool settings_load(Settings *st, const char *path) {
    FILE *f = path ? fopen(path, "r") : NULL;
    if (!f) return false;
    char key[32];
    int v;
    while (fscanf(f, "%31s %d", key, &v) == 2) {
        if (strcmp(key, "character") == 0) st->character = v;
        else if (strcmp(key, "hold_to_jump") == 0) st->hold_to_jump = v != 0;
        else if (strcmp(key, "muted") == 0) st->muted = v != 0;
    }
    fclose(f);
    return true;
}

bool settings_save(const Settings *st, const char *path) {
    FILE *f = path ? fopen(path, "w") : NULL;
    if (!f) return false;
    fprintf(f, "character %d\nhold_to_jump %d\nmuted %d\n", st->character, st->hold_to_jump ? 1 : 0, st->muted ? 1 : 0);
    return fclose(f) == 0;
}

/* ---------------------------------------------------------------- replays */

void replay_start(Replay *r, uint32_t seed, bool hold_to_jump) {
    r->seed = seed;
    r->hold_to_jump = hold_to_jump;
    r->score = 0;
    r->n = 0;
}

static bool reserve(Replay *r, int n) {
    if (n <= r->cap) return true;
    int cap = r->cap ? r->cap : 4096;
    while (cap < n) cap *= 2;
    uint8_t *in = realloc(r->in, (size_t)cap);
    if (!in) return false;
    r->in = in;
    r->cap = cap;
    return true;
}

bool replay_push(Replay *r, uint8_t input) {
    if (!reserve(r, r->n + 1)) return false;
    r->in[r->n++] = input;
    return true;
}

bool replay_copy(Replay *dst, const Replay *src) {
    if (!reserve(dst, src->n)) return false;
    dst->seed = src->seed;
    dst->hold_to_jump = src->hold_to_jump;
    dst->score = src->score;
    dst->n = src->n;
    if (src->n) memcpy(dst->in, src->in, (size_t)src->n);
    return true;
}

void replay_free(Replay *r) {
    free(r->in);
    memset(r, 0, sizeof *r);
}

bool replay_save(const Replay *r, const char *path) {
    FILE *f = path ? fopen(path, "wb") : NULL;
    if (!f) return false;
    fprintf(f, "WHEELIEUP-REPLAY 5 %u %d %d %d\n", (unsigned)r->seed, r->hold_to_jump ? 1 : 0, r->score, r->n);
    bool ok = r->n == 0 || fwrite(r->in, 1, (size_t)r->n, f) == (size_t)r->n;
    return fclose(f) == 0 && ok;
}

bool replay_load(Replay *r, const char *path) {
    FILE *f = path ? fopen(path, "rb") : NULL;
    if (!f) return false;
    unsigned seed;
    int hold, score, n;
    char tag[32];
    int version;
    bool ok = fscanf(f, "%31s %d %u %d %d %d", tag, &version, &seed, &hold, &score, &n) == 6 && version == 5 &&
              (strcmp(tag, "WHEELIEUP-REPLAY") == 0 || strcmp(tag, "UPDRAFT-REPLAY") == 0) &&
              fgetc(f) == '\n' && n >= 0 && n < (1 << 26);
    if (ok) {
        replay_start(r, seed, hold != 0);
        r->score = score;
        ok = reserve(r, n) && fread(r->in, 1, (size_t)n, f) == (size_t)n;
        if (ok) r->n = n;
    }
    fclose(f);
    if (!ok) r->n = 0;
    return ok;
}
