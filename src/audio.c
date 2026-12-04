#include "audio.h"

#include <SDL3/SDL.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define RATE 44100
#define VOICES 10
#define TAU 6.283185307179586

typedef struct { float *data; int len; } Buf;

static Buf sfx[SFX_COUNT];
static Buf music;

static SDL_AudioDeviceID dev;
static SDL_AudioStream *voices[VOICES], *music_stream;
static int next_voice;
static bool muted, music_on;

/* ================================================================ synthesis */

enum { W_SQUARE, W_TRI, W_SINE, W_SAW };

static Buf buf_new(double seconds) {
    Buf b;
    b.len = (int)(seconds * RATE);
    b.data = calloc((size_t)b.len, sizeof(float));
    if (!b.data) b.len = 0;
    return b;
}

static double wave(int kind, double ph, double duty) {
    double f = ph - floor(ph);
    switch (kind) {
    case W_SQUARE: return f < duty ? 1.0 : -1.0;
    case W_TRI: return 4.0 * fabs(f - 0.5) - 1.0;
    case W_SAW: return 2.0 * f - 1.0;
    default: return sin(TAU * f);
    }
}

static uint32_t noise_state = 0x2545f491u;
static double noise(void) {
    noise_state ^= noise_state << 13;
    noise_state ^= noise_state >> 17;
    noise_state ^= noise_state << 5;
    return (noise_state >> 8) * (2.0 / 16777216.0) - 1.0;
}

static double midi_hz(double m) { return 440.0 * pow(2.0, (m - 69.0) / 12.0); }

/* A note with an exponential pitch sweep f0 -> f1, optional vibrato, linear attack/release. */
static void tone(Buf *b, double t0, double dur, double f0, double f1, int kind, double duty,
                 double amp, double attack, double release, double vib_hz, double vib_depth) {
    int s0 = (int)(t0 * RATE), n = (int)(dur * RATE);
    double ph = 0;
    for (int i = 0; i < n; i++) {
        int k = s0 + i;
        if (k < 0) continue;
        if (k >= b->len) break;
        double t = (double)i / RATE, u = (double)i / n;
        double f = f0 * pow(f1 / f0, u);
        if (vib_depth > 0) f *= 1.0 + vib_depth * sin(TAU * vib_hz * t);
        ph += f / RATE;
        double env = 1.0;
        if (t < attack) env = t / attack;
        double rem = dur - t;
        if (rem < release) env *= rem / release;
        b->data[k] += (float)(amp * env * wave(kind, ph, duty));
    }
}

/* Filtered noise with an exponential decay. lp: 0..1 (smaller = darker). hp: subtract the lowpass. */
static void hiss(Buf *b, double t0, double dur, double amp, double lp, double decay, bool hp) {
    int s0 = (int)(t0 * RATE), n = (int)(dur * RATE);
    double y = 0;
    for (int i = 0; i < n; i++) {
        int k = s0 + i;
        if (k < 0) continue;
        if (k >= b->len) break;
        double x = noise();
        y += lp * (x - y);
        double v = hp ? x - y : y;
        double t = (double)i / RATE;
        double env = exp(-t * decay) * (1.0 - (double)i / n);
        b->data[k] += (float)(amp * env * v);
    }
}

static void kick(Buf *b, double t0, double amp) {
    int s0 = (int)(t0 * RATE), n = (int)(0.16 * RATE);
    double ph = 0;
    for (int i = 0; i < n && s0 + i < b->len; i++) {
        double t = (double)i / RATE;
        ph += (45.0 + 110.0 * exp(-t * 30.0)) / RATE;
        b->data[s0 + i] += (float)(amp * exp(-t * 22.0) * sin(TAU * ph));
    }
}

static float peak_of(const Buf *b) {
    float p = 0;
    for (int i = 0; i < b->len; i++) {
        float v = fabsf(b->data[i]);
        if (v > p) p = v;
    }
    return p;
}

static void normalize(Buf *b, float target) {
    float p = peak_of(b);
    if (p > target)
        for (int i = 0; i < b->len; i++) b->data[i] *= target / p;
}

/* ================================================================ sound effects */

static void build_sfx(void) {
    Buf *b;

    b = &sfx[SFX_JUMP0]; *b = buf_new(0.14);
    tone(b, 0, 0.13, 300, 640, W_SQUARE, 0.25, 0.28, 0.002, 0.06, 0, 0);

    b = &sfx[SFX_JUMP1]; *b = buf_new(0.18);
    tone(b, 0, 0.17, 330, 820, W_SQUARE, 0.25, 0.28, 0.002, 0.07, 0, 0);
    tone(b, 0.02, 0.15, 660, 1640, W_SQUARE, 0.125, 0.07, 0.002, 0.07, 0, 0);

    b = &sfx[SFX_JUMP2]; *b = buf_new(0.30);
    tone(b, 0, 0.25, 280, 1100, W_SQUARE, 0.25, 0.28, 0.002, 0.08, 0, 0);
    tone(b, 0.03, 0.22, 560, 2200, W_TRI, 0.5, 0.12, 0.002, 0.08, 0, 0);
    tone(b, 0.14, 0.15, 1760, 2640, W_SINE, 0.5, 0.10, 0.005, 0.10, 0, 0);

    b = &sfx[SFX_LAND]; *b = buf_new(0.12);
    hiss(b, 0, 0.10, 0.55, 0.12, 40, false);
    tone(b, 0, 0.09, 120, 55, W_SINE, 0.5, 0.35, 0.001, 0.05, 0, 0);

    b = &sfx[SFX_WALL]; *b = buf_new(0.26);
    tone(b, 0, 0.25, 420, 210, W_TRI, 0.5, 0.32, 0.002, 0.12, 22, 0.08);
    hiss(b, 0, 0.04, 0.15, 0.5, 60, true);

    b = &sfx[SFX_COMBO]; *b = buf_new(0.09);
    tone(b, 0, 0.08, 990, 1320, W_SQUARE, 0.5, 0.15, 0.002, 0.04, 0, 0);

    b = &sfx[SFX_FASTER]; *b = buf_new(0.56);
    for (int k = 0; k < 6; k++) {
        double f = (k & 1) ? 660 : 880;
        tone(b, k * 0.09, 0.08, f, f, W_SQUARE, 0.5, 0.18, 0.002, 0.02, 0, 0);
    }

    b = &sfx[SFX_OUT]; *b = buf_new(0.75);
    tone(b, 0, 0.72, 700, 70, W_SQUARE, 0.5, 0.22, 0.002, 0.2, 7, 0.04);
    hiss(b, 0, 0.2, 0.12, 0.2, 12, false);

    b = &sfx[SFX_OVER]; *b = buf_new(1.1);
    static const int over_notes[4] = {69, 65, 62, 57};
    for (int k = 0; k < 4; k++) {
        double f = midi_hz(over_notes[k]), t = k * 0.2, d = k == 3 ? 0.45 : 0.2;
        tone(b, t, d, f, f, W_TRI, 0.5, 0.30, 0.005, 0.08, k == 3 ? 5 : 0, k == 3 ? 0.01 : 0);
        tone(b, t, d, f / 2, f / 2, W_SQUARE, 0.25, 0.07, 0.005, 0.08, 0, 0);
    }

    /* combo chimes: longer and higher with each tier */
    static const int steps[] = {0, 2, 4, 7, 9, 12, 14, 16, 19, 21};
    for (int tier = 0; tier < 10; tier++) {
        b = &sfx[SFX_PRAISE0 + tier];
        int notes = 3 + tier / 2;
        double note = 0.075, hold = 0.35;
        *b = buf_new(notes * note + hold + 0.05);
        double root = 72 + tier;
        for (int k = 0; k < notes; k++) {
            double f = midi_hz(root + steps[k]);
            bool last = k == notes - 1;
            double d = last ? hold : note * 1.2;
            tone(b, k * note, d, f, f, W_TRI, 0.5, 0.26, 0.003, last ? 0.2 : 0.03, last ? 6 : 0, last ? 0.012 : 0);
            tone(b, k * note, d, f, f, W_SQUARE, 0.125, 0.06, 0.003, last ? 0.2 : 0.03, 0, 0);
            if (last && tier >= 5)
                tone(b, k * note, d, f * 2, f * 2, W_SINE, 0.5, 0.08, 0.02, 0.2, 9, 0.01);
        }
    }

    for (int i = 0; i < SFX_COUNT; i++) normalize(&sfx[i], 0.9f);
}

/* ================================================================ music */

static uint32_t mel_state = 0xC0FFEEu;
static int mel_rand(int n) {
    mel_state ^= mel_state << 13;
    mel_state ^= mel_state >> 17;
    mel_state ^= mel_state << 5;
    return (int)((mel_state >> 8) % (uint32_t)n);
}

/* An original 8-bar loop in A minor: Am F C G | Am F G E, 132 bpm. */
static void build_music(void) {
    const double bpm = 132, step = 60.0 / bpm / 4.0;
    const int bars = 8;
    static const int roots[8] = {45, 41, 48, 43, 45, 41, 43, 40};
    static const int minor[8] = {1, 0, 0, 0, 1, 0, 0, 0};
    static const int scale[] = {69, 72, 74, 76, 79, 81, 84, 86, 88};   /* A minor pentatonic */
    static const int rhythms[4][16] = {
        {1, 0, 0, 1, 0, 0, 1, 0, 1, 0, 1, 0, 0, 0, 1, 0},
        {1, 0, 1, 0, 1, 0, 0, 1, 0, 0, 1, 0, 1, 0, 0, 0},
        {1, 0, 0, 1, 0, 0, 1, 0, 0, 0, 1, 0, 1, 0, 1, 0},
        {1, 0, 0, 0, 1, 0, 1, 0, 1, 0, 0, 0, 0, 0, 0, 0},
    };
    const int nscale = (int)(sizeof scale / sizeof scale[0]);

    music = buf_new(bars * 16 * step + 0.02);
    Buf *b = &music;

    int mel[8][16];
    memset(mel, 0, sizeof mel);
    int idx = 4;
    for (int bar = 0; bar < bars; bar++) {
        if (bar == 4 || bar == 5) {             /* the answer phrase reuses bars 1-2 */
            memcpy(mel[bar], mel[bar - 4], sizeof mel[bar]);
            continue;
        }
        const int *rh = rhythms[bar % 4];
        for (int s = 0; s < 16; s++) {
            if (!rh[s]) continue;
            if (s % 8 == 0) {                   /* strong beats land on a chord tone */
                int pcs[3] = {roots[bar] % 12, (roots[bar] + (minor[bar] ? 3 : 4)) % 12, (roots[bar] + 7) % 12};
                int want = pcs[mel_rand(3)], best = idx, bestd = 99;
                for (int i = 0; i < nscale; i++)
                    for (int o = -12; o <= 12; o += 12) {
                        int m = scale[i] + o;
                        if (((m % 12) + 12) % 12 != want) continue;
                        int d = abs(i - idx);
                        if (d < bestd && m >= 67 && m <= 88) { bestd = d; best = i; }
                    }
                idx = best;
                int pc = want, m = scale[idx];
                while (((m % 12) + 12) % 12 != pc) m--;   /* chord tone at or below */
                mel[bar][s] = m;
            } else {
                idx += mel_rand(5) - 2;
                if (idx < 0) idx = 1;
                if (idx >= nscale) idx = nscale - 2;
                mel[bar][s] = scale[idx];
            }
        }
    }

    for (int bar = 0; bar < bars; bar++) {
        double t_bar = bar * 16 * step;
        int root = roots[bar];

        static const int bass_pat[8] = {0, 0, 12, 0, 0, 12, 7, 12};
        for (int k = 0; k < 8; k++) {
            double f = midi_hz(root + bass_pat[k]);
            tone(b, t_bar + k * 2 * step, step * 1.8, f, f, W_TRI, 0.5, 0.30, 0.004, 0.05, 0, 0);
        }

        for (int s = 0; s < 16; s++) {
            if (!mel[bar][s]) continue;
            int e = s + 1;
            while (e < 16 && !mel[bar][e]) e++;
            double d = (e - s) * step * 0.9;
            double f = midi_hz(mel[bar][s]);
            tone(b, t_bar + s * step, d, f, f, W_SQUARE, 0.25, 0.10, 0.004, 0.04, 5.5, 0.004);
        }

        for (int s = 0; s < 16; s++) {
            double t = t_bar + s * step;
            if (s == 0 || s == 8 || (s == 10 && bar % 2 == 1)) kick(b, t, 0.45);
            if (s == 4 || s == 12) {
                hiss(b, t, 0.14, 0.20, 0.45, 18, false);
                tone(b, t, 0.06, 190, 160, W_TRI, 0.5, 0.10, 0.001, 0.03, 0, 0);
            }
            if (s % 2 == 0) hiss(b, t, 0.03, s % 4 == 2 ? 0.07 : 0.04, 0.3, 90, true);
        }
    }

    for (int i = 0; i < b->len; i++) b->data[i] = (float)(tanh(b->data[i] * 1.1) * 0.8);
}

bool audio_build(void) {
    if (music.data) return true;
    build_sfx();
    build_music();
    for (int i = 0; i < SFX_COUNT; i++)
        if (!sfx[i].data) return false;
    return music.data != NULL;
}

int audio_len(int i) { return i >= 0 && i < SFX_COUNT ? sfx[i].len : 0; }
float audio_peak(int i) { return i >= 0 && i < SFX_COUNT ? peak_of(&sfx[i]) : 0; }
double audio_music_seconds(void) { return (double)music.len / RATE; }
float audio_music_peak(void) { return peak_of(&music); }

/* ================================================================ playback */

bool audio_open(void) {
    if (!audio_build()) return false;
    SDL_AudioSpec spec = {SDL_AUDIO_F32, 1, RATE};
    dev = SDL_OpenAudioDevice(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec);
    if (!dev) {
        SDL_Log("audio: no device (%s); playing silently", SDL_GetError());
        return false;
    }
    for (int i = 0; i < VOICES; i++) voices[i] = SDL_CreateAudioStream(&spec, &spec);
    music_stream = SDL_CreateAudioStream(&spec, &spec);
    SDL_BindAudioStreams(dev, voices, VOICES);
    SDL_BindAudioStream(dev, music_stream);
    SDL_SetAudioStreamGain(music_stream, 0.45f);
    return true;
}

void audio_close(void) {
    if (!dev) return;
    for (int i = 0; i < VOICES; i++) SDL_DestroyAudioStream(voices[i]);
    SDL_DestroyAudioStream(music_stream);
    SDL_CloseAudioDevice(dev);
    dev = 0;
}

void audio_play(int i, float gain, float pitch) {
    if (!dev || i < 0 || i >= SFX_COUNT || !sfx[i].data) return;
    SDL_AudioStream *v = voices[next_voice];
    next_voice = (next_voice + 1) % VOICES;
    SDL_ClearAudioStream(v);
    SDL_SetAudioStreamGain(v, gain);
    SDL_SetAudioStreamFrequencyRatio(v, pitch);
    SDL_PutAudioStreamData(v, sfx[i].data, sfx[i].len * (int)sizeof(float));
}

void audio_music(bool on) {
    music_on = on;
    if (dev && !on) SDL_ClearAudioStream(music_stream);
}

void audio_update(int pace) {
    if (!dev || !music_on) return;
    SDL_SetAudioStreamFrequencyRatio(music_stream, 1.0f + 0.03f * (pace > 0 ? pace : 0));
    if (SDL_GetAudioStreamQueued(music_stream) < RATE * (int)sizeof(float))
        SDL_PutAudioStreamData(music_stream, music.data, music.len * (int)sizeof(float));
}

void audio_toggle_mute(void) {
    muted = !muted;
    if (dev) SDL_SetAudioDeviceGain(dev, muted ? 0.0f : 1.0f);
}

bool audio_muted(void) { return muted; }
