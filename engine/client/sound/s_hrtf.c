/* Experimental opt-in direct-path binaural mixer adapter.
 * GPL-3.0-or-later. No geometry, reflections, diffraction or delay yet. */
#include "common.h"
#include "sound.h"
#include "client.h"
#include "sa_binaural.h"

static CVAR_DEFINE_AUTO(s_hrtf, "0", FCVAR_ARCHIVE|FCVAR_FILTERABLE, "experimental Steam Audio binaural direct sound (headphones)");

typedef struct
{
    qboolean live;
    qboolean seen;
    int tail_blocks;
    float direction[3];
} hrtf_voice_t;

static hrtf_voice_t voices[MAX_CHANNELS];
static qboolean attempted, ready, active;
static unsigned int rendered_blocks;
static float mono[SA_FRAME], left[SA_FRAME], right[SA_FRAME];

void S_HRTF_Register(void)
{
    Cvar_RegisterVariable(&s_hrtf);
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
}

qboolean S_HRTF_Active(void)
{
    return active;
}

void S_HRTF_Info(void)
{
    Con_Printf("HRTF: %s, %u source blocks rendered\n",
        active ? "active" : (s_hrtf.value > 0.0f ? SA_Error() : "off"), rendered_blocks);
}

void S_HRTF_Shutdown(void)
{
    S_HRTF_Clear();
    SA_Close();
    attempted = ready = active = false;
    rendered_blocks = 0;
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
    memset(mono, 0, sizeof(mono));
    for(int i=0; i<MAX_CHANNELS; ++i)
    {
        hrtf_voice_t *v = &voices[i];
        v->seen = false;
        if(v->tail_blocks && !snd.channels[i].sfx)
        {
            /* SDK 4.8.1 standalone verification found GetTail could return
             * zero for a late-frame impulse; zero-input Apply drains it. */
            SA_Apply(i, v->direction, mono, left, right);
            S_HRTF_Add(dst);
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
    SA_Apply(i, dir, mono, left, right);
    S_HRTF_Add(dst);
    VectorCopy(dir, v->direction);
    v->live = true;
    v->seen = true;
    v->tail_blocks = 0;
    rendered_blocks++;
}
