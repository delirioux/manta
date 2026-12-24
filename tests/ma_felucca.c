/* SPDX-License-Identifier: GPL-3.0-only */
/* MANTA through Felucca's engines on the host: the groove's notes on the real DSP (the same sources as the
 * firmware, through hostsim.c), the lift and the pump on the tracks as the firmware sets them, to a WAV. What the
 * FM-1 will play, short of its hardware; and the voice budget, the peaks and the CPU against Felucca's reference.
 *
 *   tests/ma_felucca.sh OUTDIR [SECONDS]
 *   env STYLE=0..9, SONG, ARC=0/1, BREAK=bar (a BREAK tapped at that bar), KEYUP=bar (SEQ at that bar),
 *       KEYS=bar (a key held over that bar, the hook live), KIT=0..2, PIANO/BASS/HORNS=0..7 (a part's sound), LIFT, PUMP, VOX, ENERGY, NAME (the file:
 *       OUTDIR/sill_NAME.wav); with STEMS=1 each part to its own WAV as well (the others' levels at 0) */
#define main hostsim_main
#include "hostsim.c"
#undef main
#include "ma_groove.h"
#include "ma_sounds.h"

static int env_int(const char *n, int def) { const char *v = getenv(n); return v ? atoi(v) : def; }

static ma_groove G;
static long n_on, n_off;
static uint8_t sig_loaded = 0xFF;
static int only_part = -1;
static int only_events = -1;                     /* EVENTS=p: only part p's events sound (MA_KEYS: the upright beside the guitar) */

static void sound(void *ctx, const ma_event *e)
{
    (void)ctx;
    int n, vel;
    if (only_events >= 0 && e->part != only_events)
        return;
    track_t *t = &trk[mas_route(&G, e, &n, &vel)];
    if (n < 0)
        return;
    if (e->on) {
        trk_note_on(t, (uint32_t)n, (uint32_t)vel);
        n_on++;
    }
    else { trk_note_off(t, (uint32_t)n); n_off++; }
}

/* a sound into a part's track, as ma_fw.c loads it */
static void host_own(track_t *t, const preset_t *pr)
{
    static const uint8_t FX_DEF[4] = {0, 24, 28, 36};
    for (int i = 0; i < 8; i++) t->p[P_E0 + i] = pr->e[i];
    t->p[P_ATK] = pr->env[0];
    t->p[P_DEC] = pr->env[1];
    t->p[P_SUS] = pr->env[2];
    t->p[P_REL] = pr->env[3];
    t->p[P_ED_FLT] = pr->fenv;
    t->p[P_VOICE] = pr->mono ? V_LEGATO : V_POLY;
    for (int i = 0; i < 4; i++) t->p[P_DIST + i] = (int16_t)(pr->fx[i] ? pr->fx[i] - 1 : FX_DEF[i]);
}
static void host_fm6(track_t *t, const uint8_t *packed)
{
    uint32_t tr = (uint32_t)(t - trk) % NTRK;
    uint8_t v[FP_SIZE + 1u];
    fm6_unpack(packed, v);
    fm6_set_patch(tr, v);
    t->p[P_E7] = FM6_OWN;
    fm6_slot[tr] = FM6_OWN;
}
static void load_parts(void)
{
    for (int p = 0; p < 3; ++p) {
        const mas_sound *snd = mas_of(&G, p);
        host_preset(&trk[p], snd->engine, snd->preset);
        if (snd->own) host_own(&trk[p], snd->own);
        if (snd->fm6) host_fm6(&trk[p], snd->fm6);
    }
    host_preset(&trk[3], mas_kit_engine(), 0);
    trk[3].p[P_E0] = MAS_SET_BAND;
    for (int p = 0; p < MA_TRACKS; ++p) {
        mas_track(&trk[p], &G, p);
        if (only_part >= 0 && p != only_part) trk[p].p[P_LEVEL] = 0;
    }
    mas_song(&G.s);
    mas_flags(&G);
    sig_loaded = G.sound_sig;
}

int main(int argc, char **argv)
{
    const char *dir = argc > 1 ? argv[1] : ".";
    int seconds = argc > 2 ? atoi(argv[2]) : 0;
    char path[512];
    host_tracks_init();
    ma_init(&G, (float)FS);
    if (getenv("STYLE")) ma_style_apply(&G.s, env_int("STYLE", 0));
    G.s.song = (uint16_t)env_int("SONG", 0);
    ma_song_sounds(&G.s);                         /* (the song's sounds from its style's pool) */
    G.s.arc = (uint8_t)env_int("ARC", 1);
    if (getenv("KIT")) G.s.snd[3] = (uint8_t)env_int("KIT", 0);
    if (getenv("HEAT")) G.s.heat = (uint8_t)env_int("HEAT", 70);
    if (getenv("MUTE")) G.s.mute = (uint8_t)env_int("MUTE", 0);
    if (getenv("HORNS")) G.s.snd[MA_HORNS] = (uint8_t)env_int("HORNS", 0);
    if (getenv("PIANO")) G.s.snd[MA_PIANO] = (uint8_t)env_int("PIANO", 0);
    if (getenv("BASS")) G.s.snd[MA_BASS] = (uint8_t)env_int("BASS", 0);
    only_events = env_int("EVENTS", -1);
    if (getenv("GLUE")) G.s.glue = (uint8_t)env_int("GLUE", 2);
    if (getenv("P3")) G.s.p3mode = (uint8_t)env_int("P3", 0);
    only_part = env_int("PART", -1);
    ma_settings_fix(&G.s);
    ma_rebuild(&G);
    ma_set_sound(&G, sound, 0);
    const char *name = getenv("NAME") ? getenv("NAME") : "groove";
    snprintf(path, sizeof path, "%s/manta_%s.wav", dir, name);
    load_parts();
    FILE *w = fopen(path, "wb");
    if (!w) { fprintf(stderr, "cannot write %s\n", path); return 1; }
    wav_hdr(w, 0);
    ma_play(&G, true);
    load_parts();
    int brk_at = env_int("BREAK", -1), keyup_at = env_int("KEYUP", -1), keys_at = env_int("KEYS", -1);
    long f = 0, limit = (seconds > 0 ? (long)seconds : 40L) * FS, tail = -1;
    uint32_t busy_max = 0, clips = 0, kills0 = voice_kills;
    int32_t peak = 0;
    uint64_t mix_ns = 0;
    int last_bar = -1;
    while (1) {
        int32_t o[2 * CTL];
        ma_process(&G, CTL);
        if (G.sound_sig != sig_loaded) load_parts();
        mas_block(&G);
        if (G.bar != last_bar && G.step == 0) {
            last_bar = G.bar;
            if (G.bar == brk_at) ma_band_hit(&G, true);
            if (G.bar == brk_at) ma_band_hit(&G, false);
            if (G.bar == keyup_at) ma_mambo(&G);
            if (G.bar == keys_at) ma_key(&G, 13, 66, true);
            if (G.bar == keys_at + 1) ma_key(&G, 13, 66, false);
            if (getenv("TRACE"))
                fprintf(stderr, "bar %3d  %-6s  chord %-7s tone %3d  muted %d%d%d%d\n", G.bar, ma_sec_name(G.sec),
                        G.loop[ma_chord_now(&G)].name, G.tone[2], G.muted[0], G.muted[1], G.muted[2], G.muted[3]);
        }
        uint64_t t0 = now_ns();
        mix_block(o, CTL);
        mix_ns += now_ns() - t0;
        uint32_t b = busy_now();
        if (b > busy_max) busy_max = b;
        for (int i = 0; i < 2 * CTL; ++i) {
            int32_t v = o[i] < 0 ? -o[i] : o[i];
            if (v > peak) peak = v;
            if (v >= 32700) clips++;
        }
        for (int i = 0; i < CTL; ++i) wav_put(w, o[2 * i], o[2 * i + 1]);
        f += CTL;
        if (tail < 0 && f >= limit) { ma_play(&G, false); tail = 3L * FS; }
        if (tail >= 0 && (tail -= CTL) <= 0) break;
    }
    fseek(w, 0, SEEK_SET);
    wav_hdr(w, (uint32_t)f);
    fclose(w);
    printf("%s: %.1f s, %s, %ld on, %ld off, voices at most %u, %u stolen, peak %d (%.1f dBFS), %u clipped, mix %.0f ns/sample\n",
           path, (double)f / FS, ma_style_name(G.s.style), n_on, n_off, busy_max, voice_kills - kills0, peak,
           20.0 * log10((double)peak / 32768.0), clips, (double)mix_ns / (double)f);
    return 0;
}
