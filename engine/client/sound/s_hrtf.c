/* Experimental opt-in direct-path binaural mixer adapter.
 * GPL-3.0-or-later. Direct 3-band occlusion; no reflections, diffraction or delay yet. */
#include "common.h"
#include "sound.h"
#include "client.h"
#include "sa_binaural.h"
#include "sa_occlusion.h"
#include "pm_local.h"

static CVAR_DEFINE_AUTO(s_hrtf, "0", FCVAR_ARCHIVE|FCVAR_FILTERABLE, "experimental Steam Audio binaural direct sound (headphones)");
static CVAR_DEFINE_AUTO(s_hrtf_occlusion, "0", FCVAR_ARCHIVE|FCVAR_FILTERABLE, "experimental geometry-dependent direct sound occlusion");

typedef struct
{
    qboolean live;
    qboolean seen;
    int tail_blocks;
    float direction[3];
    sa_occ_filter_t occlusion;
    qboolean occ_valid;
    double last_probe;
    float visibility;
} hrtf_voice_t;

static hrtf_voice_t voices[MAX_CHANNELS];
static qboolean attempted, ready, active;
static unsigned int rendered_blocks;
static unsigned int occ_traces, occ_probes;
static int occ_cursor, occ_ignore_ent;
static qboolean occ_geometry;
static float mono[SA_FRAME], left[SA_FRAME], right[SA_FRAME];

void S_HRTF_Register(void)
{
    Cvar_RegisterVariable(&s_hrtf);
    Cvar_RegisterVariable(&s_hrtf_occlusion);
}

static void S_HRTF_ResetVoice(int i)
{
    if(voices[i].live || voices[i].tail_blocks)
        SA_Reset(i);
    memset(&voices[i], 0, sizeof(voices[i]));
}

void S_HRTF_Clear(void)
{
    for(int i=0; i<MAX_CHANNELS; ++i)
        S_HRTF_ResetVoice(i);
    occ_cursor = 0;
}

void S_HRTF_ResetChannel(const channel_t *ch)
{
    int i = ch - snd.channels;
    if(i >= 0 && i < MAX_CHANNELS)
        S_HRTF_ResetVoice(i);
}

void S_HRTF_FreeChannel(const channel_t *ch)
{
    int i = ch - snd.channels;
    if(i < 0 || i >= MAX_CHANNELS)
        return;
    if(active && voices[i].live && FBitSet(ch->flags, FL_CHAN_FINISHED))
    {
        /* Drain the finite HRTF impulse response after a natural end.
         * 4 zero-input frames accommodate the default dataset at 44.1 kHz.
         * Explicit stops/reuse reset immediately. */
        voices[i].live = false;
        voices[i].tail_blocks = 4;
    }
    else
        S_HRTF_ResetVoice(i);
}

/* Reuse prediction's point-hull brush trace, including transformed doors
 * and moving BSP geometry. Ignore actors, custom callbacks, triggers and
 * the emitter's own brush (a moving door must not muffle itself).
 * Called sequentially, before the DMA painting lock; no change to game state. */
static int S_HRTF_OccIgnore(physent_t *pe)
{
    if(!pe->model || pe->model->type != mod_brush || pe->solid != SOLID_BSP)
        return 1;
    return occ_ignore_ent > 0 && pe->info == occ_ignore_ent;
}

static int S_HRTF_OccClearRay(const float from[3], const float to[3], void *user)
{
    playermove_t *pmove = user;
    vec3_t a, b;
    pmtrace_t tr;
    VectorCopy(from, a);
    VectorCopy(to, b);
    tr = PM_PlayerTraceExt(pmove, a, b, PM_STUDIO_IGNORE|PM_CUSTOM_IGNORE,
        pmove->numphysent, pmove->physents, -1, S_HRTF_OccIgnore);
    occ_traces++;
    return !tr.startsolid && !tr.allsolid && tr.fraction >= 1.0f;
}

static void S_HRTF_OccUpdate(void)
{
    const double now = host.realtime;
    playermove_t *pmove = clgame.pmove;
    int n = bound(0, snd.total_channels, MAX_CHANNELS);
    int budget = 12;
    int start, last, old_hull;

    occ_geometry = active && s_hrtf_occlusion.value > 0.0f &&
        CL_IsInGame() && !cl.paused && cls.key_dest != key_menu && !cl.background &&
        cl.worldmodel && pmove && pmove->numphysent > 0 &&
        pmove->physents[0].model == cl.worldmodel;

    if(!occ_geometry)
    {
        /* Disabling or losing a valid scene restores the original sound
         * smoothly. No ray queries and no leakage of stale wall state. */
        for(int i=0; i<MAX_CHANNELS; ++i)
        {
            hrtf_voice_t *v = &voices[i];
            if(v->occ_valid)
            {
                v->occ_valid = false;
                v->visibility = 1.0f;
                SA_OCC_SetVisibility(&v->occlusion, 1.0f, !v->live && !v->tail_blocks);
            }
        }
        return;
    }
    if(n <= 0) return;
    start = occ_cursor % n;
    last = start;
    old_hull = pmove->usehull;
    pmove->usehull = 2; /* point hull, not player dimensions */

    /* First probe new sources (one-shots should start already occluded),
     * then refresh old sources roughly every 50 ms. Round-robin, bounded
     * 12 bundles/60 point traces per update. Cached results survive
     * arbitrary 256-sample mixer blocks. */
    for(int pass=0; pass<2 && budget>0; ++pass)
    {
        for(int j=0; j<n && budget>0; ++j)
        {
            int i = (start+j) % n;
            channel_t *ch = &snd.channels[i];
            hrtf_voice_t *v = &voices[i];
            float dir[3], visibility;
            int gain;
            if((pass == 0 && v->occ_valid) || (pass == 1 && !v->occ_valid))
                continue;
            if(v->occ_valid && now >= v->last_probe && now - v->last_probe < 0.05)
                continue;
            if(!ch->sfx || !ch->sfx->cache || (ch->leftvol<8 && ch->rightvol<8) ||
               !S_HRTF_Direction(i, ch, ch->sfx->cache, dir, &gain))
                continue;
            occ_ignore_ent = ch->entnum;
            visibility = SA_OCC_Visibility(snd.origin, ch->origin, 6.0f,
                S_HRTF_OccClearRay, pmove);
            SA_OCC_SetVisibility(&v->occlusion, visibility, !v->live && !v->tail_blocks);
            v->visibility = visibility;
            v->occ_valid = true;
            v->last_probe = now;
            occ_probes++;
            last = (i+1) % n;
            budget--;
        }
    }
    pmove->usehull = old_hull;
    occ_ignore_ent = 0;
    occ_cursor = last;
}

void S_HRTF_Update(void)
{
    /* Called outside the DMA painting lock. No SDK allocation in the mixer. */
    const qboolean wanted = s_hrtf.value > 0.0f &&
        snd.format.speed == SOUND_44k && snd.format.channels == 2 &&
        snd.format.width == 2 && snd.samples / 2 >= SA_FRAME &&
        !clgame.soundFuncs.pfnS_Spatialize && !clgame.soundFuncs.pfnS_PaintChannels;
    if(!wanted)
    {
        if(active) S_HRTF_Clear();
        active = false;
        occ_geometry = false;
        attempted = false; /* toggling off/on retries a missing DLL */
        return;
    }
    if(!ready && !attempted)
    {
        attempted = true;
        ready = SA_Open(NULL, snd.format.speed, MAX_CHANNELS);
        if(ready)
            Con_Printf("HRTF: Steam Audio ready (44.1 kHz, 256-frame, default RMS HRTF)\n");
        else
            Con_Printf("HRTF: %s; using legacy mixer\n", SA_Error());
    }
    active = ready;
    S_HRTF_OccUpdate();
}

qboolean S_HRTF_Active(void)
{
    return active;
}

void S_HRTF_Info(void)
{
    Con_Printf("HRTF: %s, %u source blocks rendered\n",
        active ? "active" : (s_hrtf.value > 0.0f ? SA_Error() : "off"), rendered_blocks);
    int tracked = 0, blocked = 0;
    for(int i=0; i<MAX_CHANNELS; ++i)
    {
        if(!voices[i].occ_valid || !snd.channels[i].sfx) continue;
        tracked++;
        if(voices[i].visibility < 0.999f) blocked++;
    }
    Con_Printf("Occlusion: %s; %d tracked, %d obstructed; %u probes, %u traces\n",
        occ_geometry ? "active" : (s_hrtf_occlusion.value > 0.0f ? "waiting for HRTF/world" : "off"),
        tracked, blocked, occ_probes, occ_traces);
}

void S_HRTF_InfoSource(const channel_t *ch)
{
    const int i = ch - snd.channels;
    if(i < 0 || i >= MAX_CHANNELS) return;
    const hrtf_voice_t *v = &voices[i];
    Con_Printf("  HRTF: %s\n", active && v->live ? "rendering" : "not rendering");
    if(v->occ_valid && occ_geometry)
        Con_Printf("  Direct path %.0f%% clear; gain L/M/H %.3f/%.3f/%.3f (target %.3f/%.3f/%.3f)\n",
            100.0f*v->visibility, v->occlusion.gain[0], v->occlusion.gain[1], v->occlusion.gain[2],
            v->occlusion.target[0], v->occlusion.target[1], v->occlusion.target[2]);
    else
        Con_Printf("  No current occlusion probe (off, out of range or waiting for geometry).\n");
}

void S_HRTF_Shutdown(void)
{
    S_HRTF_Clear();
    SA_Close();
    attempted = ready = active = false;
    rendered_blocks = occ_probes = occ_traces = 0;
    occ_geometry = false;
}

static void S_HRTF_Add(portable_samplepair_t *dst)
{
    for(int n=0; n<SA_FRAME; ++n)
    {
        /* Reject NaNs and bound pathological peaks before integer conversion.
         * Retain the engine's master volume and final mix clipping. */
        float l = left[n], r = right[n];
        if(l == l) dst[n].left += (int)(bound(-4.0f, l, 4.0f) * 32768.0f);
        if(r == r) dst[n].right += (int)(bound(-4.0f, r, 4.0f) * 32768.0f);
    }
}

void S_HRTF_BeginBlock(portable_samplepair_t *dst)
{
    for(int i=0; i<MAX_CHANNELS; ++i)
    {
        hrtf_voice_t *v = &voices[i];
        v->seen = false;
        if(v->tail_blocks && !snd.channels[i].sfx)
        {
            /* SDK 4.8.1 standalone verification found GetTail could return
             * zero for a late-frame impulse; zero-input Apply drains it. */
            memset(mono, 0, sizeof(mono));
            SA_OCC_Apply(&v->occlusion, mono, SA_FRAME);
            SA_Apply(i, v->direction, mono, left, right);
            if(!S_Diag_Only()) S_HRTF_Add(dst);
            if(!--v->tail_blocks) SA_Reset(i);
        }
        else if(v->tail_blocks)
            S_HRTF_ResetVoice(i);
    }
}

void S_HRTF_EndBlock(void)
{
    for(int i=0; i<MAX_CHANNELS; ++i)
        if(voices[i].live && !voices[i].seen)
            S_HRTF_ResetVoice(i);
}

qboolean S_HRTF_Direction(int i, const channel_t *ch, const wavdata_t *sc, float dir[3], int *gain)
{
    vec3_t delta;
    float dist, local_length, vol;
    if(i < NUM_AMBIENTS || sc->channels != 1 || ch->words || ch->entnum == snd.entnum ||
        ch->entchannel == CHAN_STREAM || FBitSet(ch->flags, FL_CHAN_LOCAL_SOUND) ||
        ch->dist_mult <= 0.0f)
        return false;
    VectorSubtract(ch->origin, snd.origin, delta);
    dist = VectorNormalizeLength(delta);
    if(!(dist > 0.001f)) return false;
    dir[0] = DotProduct(delta, snd.right);
    dir[1] = DotProduct(delta, snd.up);
    dir[2] = -DotProduct(delta, snd.forward); /* Steam Audio forward is -Z. */
    local_length = VectorNormalizeLength(dir);
    if(!(local_length > 0.9f)) return false;
    /* Reuse original linear distance attenuation without the legacy pan. */
    vol = ch->master_vol * (1.0f - dist * ch->dist_mult);
    if(!(vol > 0.0f)) return false;
    *gain = (int)(bound(0.0f, vol, 255.0f) + 0.5f);
    return *gain > 0;
}

void S_HRTF_Render(int i, portable_samplepair_t *dst, const portable_samplepair_t *dry, const float dir[3])
{
    hrtf_voice_t *v = &voices[i];
    if(!v->live) SA_Reset(i);
    for(int n=0; n<SA_FRAME; ++n)
        mono[n] = dry[n].left / 32768.0f;
    SA_OCC_Apply(&v->occlusion, mono, SA_FRAME);
    SA_Apply(i, dir, mono, left, right);
    S_HRTF_Add(dst);
    VectorCopy(dir, v->direction);
    v->live = true;
    v->seen = true;
    v->tail_blocks = 0;
    rendered_blocks++;
}
