/* Wheelie Up — all sound is synthesized at startup (no audio files). */
#ifndef WHEELIEUP_AUDIO_H
#define WHEELIEUP_AUDIO_H

#include <stdbool.h>

enum {
    SFX_JUMP0, SFX_JUMP1, SFX_JUMP2,    /* small, medium, big jump */
    SFX_LAND, SFX_WALL, SFX_COMBO, SFX_FASTER, SFX_OUT, SFX_OVER,
    SFX_PRAISE0,                        /* + tier 0..9 */
    SFX_COUNT = SFX_PRAISE0 + 10,
};

bool audio_build(void);                 /* synthesize everything; no device needed */
int audio_len(int sfx);                 /* samples */
float audio_peak(int sfx);
double audio_music_seconds(void);
float audio_music_peak(void);

bool audio_open(void);                  /* false = no device; the game stays silent */
void audio_close(void);
void audio_play(int sfx, float gain, float pitch);
void audio_music(bool on);
void audio_update(int pace);            /* keep the music fed; it speeds up with pace */
void audio_toggle_mute(void);
bool audio_muted(void);

#endif
