/* Wheelie Up — what is kept between runs: the high-score table and replays. */
#ifndef WHEELIEUP_SAVE_H
#define WHEELIEUP_SAVE_H

#include <stdbool.h>
#include <stdint.h>

#define MAX_SCORES 10

typedef struct {
    int score, floor, combo;
    int64_t when;               /* unix seconds */
} ScoreEntry;

typedef struct {
    ScoreEntry e[MAX_SCORES];   /* best first */
    int n;
} Scores;

/* A run is fully described by its seed, the jump option and one input byte per tick. */
typedef struct {
    uint32_t seed;
    bool hold_to_jump;
    int score;
    int n, cap;
    uint8_t *in;
} Replay;

typedef struct {
    int character;
    bool hold_to_jump, muted;
} Settings;

char *save_path(const char *name);      /* in the user's app-data folder; free() it */

int scores_insert(Scores *s, ScoreEntry e);     /* rank 0..9, or -1 if it didn't make the table */
bool scores_load(Scores *s, const char *path);
bool scores_save(const Scores *s, const char *path);

bool settings_load(Settings *st, const char *path);   /* leaves fields it can't read alone */
bool settings_save(const Settings *st, const char *path);

void replay_start(Replay *r, uint32_t seed, bool hold_to_jump);
bool replay_push(Replay *r, uint8_t input);
bool replay_copy(Replay *dst, const Replay *src);
void replay_free(Replay *r);
bool replay_load(Replay *r, const char *path);
bool replay_save(const Replay *r, const char *path);

#endif
