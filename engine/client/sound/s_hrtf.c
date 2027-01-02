/* Experimental opt-in direct-path binaural mixer adapter.
 * GPL-3.0-or-later. Direct three-band occlusion and bounded secondary diffraction; no reflections or absolute delay. */
#include "common.h"
#include "sound.h"
#include "client.h"
#include "sa_binaural.h"
#include "sa_occlusion.h"
#include "sa_diffraction.h"
#include "pm_local.h"

static CVAR_DEFINE_AUTO(s_hrtf, "0", FCVAR_ARCHIVE|FCVAR_FILTERABLE, "experimental Steam Audio binaural direct sound (headphones)");
static CVAR_DEFINE_AUTO(s_hrtf_occlusion, "0", FCVAR_ARCHIVE|FCVAR_FILTERABLE, "experimental geometry-dependent direct sound occlusion");

static CVAR_DEFINE_AUTO(s_hrtf_diffraction, "0", FCVAR_ARCHIVE|FCVAR_FILTERABLE, "experimental validated around-corner acoustic path");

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
    sa_dif_path_t dif_path;
    sa_occ_filter_t dif_filter;
    double last_dif_probe;
    qboolean dif_valid, dif_probed, dif_live;
    int dif_silent_blocks;
    float dif_worlddir[3], dif_direction[3];
} hrtf_voice_t;

static hrtf_voice_t voices[MAX_CHANNELS];
static qboolean attempted, ready, active;
static unsigned int rendered_blocks;
static unsigned int occ_traces, occ_probes;
static int occ_cursor, occ_ignore_ent;
static qboolean occ_geometry, dif_available;
static unsigned int dif_traces, dif_probes, dif_blocks;
static int dif_cursor;
static float mono[SA_FRAME], left[SA_FRAME], right[SA_FRAME];

void S_HRTF_Register(void)
{
    Cvar_RegisterVariable(&s_hrtf);
    Cvar_RegisterVariable(&s_hrtf_occlusion);
    Cvar_RegisterVariable(&s_hrtf_diffraction);
}

static void S_HRTF_ResetVoice(int i)
{
    if(voices[i].live || voices[i].tail_blocks)
        SA_Reset(i);
    if(voices[i].dif_live && dif_available) SA_Reset(MAX_CHANNELS+i);
    memset(&voices[i], 0, sizeof(voices[i]));
}

void S_HRTF_Clear(void)
{
    for(int i=0; i<MAX_CHANNELS; ++i)
        S_HRTF_ResetVoice(i);
    occ_cursor = dif_cursor = 0;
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

/* Independent secondary path search. Bounded to one search / 128 additional
 * point traces per update, priority for the local diagnostic voice.
 * Every accepted path is revalidated; stale results fade away. */
static float S_HRTF_DifTrace(const float from[3], const float to[3], void *user)
{
    playermove_t *pmove = user;
    vec3_t a,b;
    VectorCopy(from,a);
    VectorCopy(to,b);
    pmtrace_t tr = PM_PlayerTraceExt(pmove,a,b,PM_STUDIO_IGNORE|PM_CUSTOM_IGNORE,
        pmove->numphysent,pmove->physents,-1,S_HRTF_OccIgnore);
    dif_traces++;
    return tr.startsolid || tr.allsolid ? 0.0f : tr.fraction;
}

static void S_HRTF_DifGain(hrtf_voice_t *v)
{
    float gain[3] = {0,0,0};
    if(v->dif_valid)
        for(int k=0;k<3;k++) gain[k]=v->dif_path.gain[k]*(1.0f-v->visibility);
    if(v->dif_valid || v->dif_filter.initialized)
    {
        if(!v->dif_filter.initialized && v->live)
        {
            const float silence[3]={0,0,0};
            SA_OCC_SetGains(&v->dif_filter,silence,1);
        }
        SA_OCC_SetGains(&v->dif_filter,gain,!v->live && !v->tail_blocks);
    }
}

static void S_HRTF_DifUpdate(void)
{
    const double now=host.realtime;
    const qboolean enabled=dif_available && occ_geometry && s_hrtf_diffraction.value>0.0f;
    playermove_t *pmove=clgame.pmove;
    int n=bound(0,snd.total_channels,MAX_CHANNELS);
    int selected=-1;
    for(int i=0;i<MAX_CHANNELS;i++)
    {
        hrtf_voice_t *v=&voices[i];
        if(!enabled || !snd.channels[i].sfx || !v->occ_valid || v->visibility>=0.999f ||
            now<v->last_probe || now-v->last_probe>0.25)
        {
            v->dif_valid=false;
            v->dif_probed=false;
        }
        else if(now<v->last_dif_probe || now-v->last_dif_probe>0.30)
            v->dif_valid=false;
        S_HRTF_DifGain(v);
    }
    if(!enabled || n<=0) return;
    for(int pass=0;pass<2 && selected<0;pass++)
      for(int j=0;j<n;j++)
      {
        int i=(dif_cursor+j)%n;
        channel_t *ch=&snd.channels[i];
        hrtf_voice_t *v=&voices[i];
        if(pass==0 && !S_Diag_IsSource(ch)) continue;
        if(!ch->sfx || !ch->sfx->cache || !v->occ_valid || v->visibility>=0.999f ||
            now<v->last_probe || now-v->last_probe>0.25 ||
            (ch->leftvol<8 && ch->rightvol<8)) continue;
        if(v->dif_probed && now>=v->last_dif_probe &&
            now-v->last_dif_probe<(v->dif_valid?0.075:0.15)) continue;
        selected=i;
        break;
      }
    if(selected<0) return;
    channel_t *ch=&snd.channels[selected];
    hrtf_voice_t *v=&voices[selected];
    sa_dif_path_t path;
    int old_hull=pmove->usehull;
    pmove->usehull=2;
    occ_ignore_ent=ch->entnum;
    v->dif_valid=SA_DIF_Find(snd.origin,ch->origin,&v->dif_path,
        S_HRTF_DifTrace,pmove,SA_DIF_MAX_RAYS,&path);
    occ_ignore_ent=0;
    pmove->usehull=old_hull;
    if(v->dif_valid) v->dif_path=path; /* retain old direction during fade-out */
    v->last_dif_probe=now;
    v->dif_probed=true;
    S_HRTF_DifGain(v);
    dif_probes++;
    dif_cursor=(selected+1)%n;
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
        /* A separate binaural effect per secondary arrival. Fall back to
         * the original direct-only allocation if the larger pool fails. */
        dif_available = SA_Open(NULL, snd.format.speed, 2*MAX_CHANNELS);
        ready = dif_available || SA_Open(NULL, snd.format.speed, MAX_CHANNELS);
        if(ready && !dif_available)
            Con_Printf("HRTF: secondary effect pool unavailable; direct sound only\n");
        if(ready)
            Con_Printf("HRTF: Steam Audio ready (44.1 kHz, 256-frame, default RMS HRTF)\n");
        else
            Con_Printf("HRTF: %s; using legacy mixer\n", SA_Error());
    }
    active = ready;
    S_HRTF_OccUpdate();
    S_HRTF_DifUpdate();
}

qboolean S_HRTF_Active(void)
{
    return active;
}

void S_HRTF_Info(void)
{
    Con_Printf("HRTF: %s, %u source blocks rendered\n",
        active ? "active" : (s_hrtf.value > 0.0f ? SA_Error() : "off"), rendered_blocks);
    int tracked = 0, blocked = 0, indirect = 0;
    for(int i=0; i<MAX_CHANNELS; ++i)
    {
        if(!voices[i].occ_valid || !snd.channels[i].sfx) continue;
        tracked++;
        if(voices[i].visibility < 0.999f) blocked++;
        if(voices[i].dif_valid) indirect++;
    }
    Con_Printf("Occlusion: %s; %d tracked, %d obstructed; %u probes, %u traces\n",
        occ_geometry ? "active" : (s_hrtf_occlusion.value > 0.0f ? "waiting for HRTF/world" : "off"),
        tracked, blocked, occ_probes, occ_traces);
    Con_Printf("Diffraction: %s; %d verified paths, %u probes, %u traces, %u secondary blocks\n",
        !dif_available ? "unavailable" : s_hrtf_diffraction.value<=0 ? "off" : !occ_geometry ? "waiting for occlusion/world" : "active",
        indirect,dif_probes,dif_traces,dif_blocks);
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
    if(v->dif_valid)
    {
        const sa_dif_path_t *p=&v->dif_path;
        Con_Printf("  Diffraction: %d bend(s), path %.1f, extra %.1f, first arrival (%.1f %.1f %.1f)\n",
            p->bends,p->length,p->excess,p->points[0][0],p->points[0][1],p->points[0][2]);
        Con_Printf("  Secondary gain L/M/H %.3f/%.3f/%.3f (target %.3f/%.3f/%.3f)\n",
            v->dif_filter.gain[0],v->dif_filter.gain[1],v->dif_filter.gain[2],
            v->dif_filter.target[0],v->dif_filter.target[1],v->dif_filter.target[2]);
    }
    else Con_Printf("  Diffraction: %s\n",s_hrtf_diffraction.value<=0?"off":!dif_available?"effect pool unavailable":"no verified path");
}

void S_HRTF_Shutdown(void)
{
    S_HRTF_Clear();
    SA_Close();
    attempted = ready = active = false;
    rendered_blocks = occ_probes = occ_traces = 0;
    occ_geometry = dif_available = false;
    dif_traces = dif_probes = dif_blocks = 0;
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

/* A separately filtered, binaural secondary arrival. No propagation
 * delay or moving delay line; smooth world-space direction independently of
 * the instantaneous listener rotation. Also drain the second HRTF tail. */
static void S_HRTF_DifRender(int i, portable_samplepair_t *dst, const portable_samplepair_t *dry)
{
    hrtf_voice_t *v=&voices[i];
    sa_occ_filter_t *f=&v->dif_filter;
    if(!dif_available || !f->initialized) return;
    if(!v->dif_live && f->target[0]<=0.0001f && f->gain[0]<=0.0001f) return;
    if(!v->dif_live)
    {
        SA_Reset(MAX_CHANNELS+i);
        v->dif_silent_blocks=0;
        VectorClear(v->dif_worlddir);
        v->dif_live=true;
    }
    if(dry)
    {
        vec3_t d,local;
        VectorSubtract(v->dif_path.points[0],snd.origin,d);
        if(VectorNormalizeLength(d)>0.01f)
        {
            if(VectorNormalizeLength(v->dif_worlddir)<0.01f)
                VectorCopy(d,v->dif_worlddir);
            else
            {
                /* ~40 ms smoothing at 256 samples / 44.1 kHz. */
                for(int k=0;k<3;k++) local[k]=0.865f*v->dif_worlddir[k]+0.135f*d[k];
                if(VectorNormalizeLength(local)>0.01f) VectorCopy(local,v->dif_worlddir);
                else VectorCopy(d,v->dif_worlddir);
            }
        }
        local[0]=DotProduct(v->dif_worlddir,snd.right);
        local[1]=DotProduct(v->dif_worlddir,snd.up);
        local[2]=-DotProduct(v->dif_worlddir,snd.forward);
        if(VectorNormalizeLength(local)>0.9f) VectorCopy(local,v->dif_direction);
        else VectorCopy(v->direction,v->dif_direction);
        for(int n=0;n<SA_FRAME;n++) mono[n]=dry[n].left/32768.0f;
    }
    else memset(mono,0,sizeof(mono));
    SA_OCC_Apply(f,mono,SA_FRAME);
    SA_Apply(MAX_CHANNELS+i,v->dif_direction,mono,left,right);
    if(dst) S_HRTF_Add(dst);
    dif_blocks++;
    if(f->gain[0]<=0.0001f && f->target[0]<=0.0001f)
    {
        if(++v->dif_silent_blocks>=4)
        {
            SA_Reset(MAX_CHANNELS+i);
            v->dif_live=false;
        }
    }
    else v->dif_silent_blocks=0;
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
            S_HRTF_DifRender(i,S_Diag_Only()?NULL:dst,NULL);
            if(!--v->tail_blocks)
            {
                SA_Reset(i);
                if(v->dif_live) SA_Reset(MAX_CHANNELS+i);
                v->dif_live=false;
            }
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
    S_HRTF_DifRender(i,dst,dry);
    v->live = true;
    v->seen = true;
    v->tail_blocks = 0;
    rendered_blocks++;
}

