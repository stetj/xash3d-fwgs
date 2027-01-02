/* Experimental opt-in direct-path binaural mixer adapter.
 * GPL-3.0-or-later. Direct occlusion, diffraction and verified first-order reflections; no absolute delay. */
#include "common.h"
#include "sound.h"
#include "client.h"
#include "sa_binaural.h"
#include "sa_occlusion.h"
#include "sa_diffraction.h"
#include "sa_reflection.h"
#include "sa_room.h"
#include "pm_local.h"

static CVAR_DEFINE_AUTO(s_hrtf, "0", FCVAR_ARCHIVE|FCVAR_FILTERABLE, "experimental Steam Audio binaural direct sound (headphones)");
static CVAR_DEFINE_AUTO(s_hrtf_occlusion, "0", FCVAR_ARCHIVE|FCVAR_FILTERABLE, "experimental geometry-dependent direct sound occlusion");

static CVAR_DEFINE_AUTO(s_hrtf_diffraction, "0", FCVAR_ARCHIVE|FCVAR_FILTERABLE, "experimental validated around-corner acoustic path");

static CVAR_DEFINE_AUTO(s_hrtf_edge_blend, "1", FCVAR_ARCHIVE|FCVAR_FILTERABLE, "experimental adaptive edge visibility and coordinated diffraction blend");
static CVAR_DEFINE_AUTO(s_hrtf_response, "1", FCVAR_ARCHIVE|FCVAR_FILTERABLE, "acoustic response: 0 legacy, 1 faster probes, 2 faster probes and direct/diffraction gain");
static CVAR_DEFINE_AUTO(s_hrtf_reflections, "0", FCVAR_ARCHIVE|FCVAR_FILTERABLE, "experimental first-order acoustic reflections");
static CVAR_DEFINE_AUTO(s_hrtf_reflect_db, "-12", FCVAR_ARCHIVE|FCVAR_FILTERABLE, "relative reflection mix in dB (-30 to -6)");
static CVAR_DEFINE_AUTO(s_hrtf_room, "0", FCVAR_ARCHIVE|FCVAR_FILTERABLE, "experimental geometry-derived late room reverberation (replaces legacy DSP)");
static CVAR_DEFINE_AUTO(s_hrtf_room_db, "-9", FCVAR_ARCHIVE|FCVAR_FILTERABLE, "late room wet mix in dB (-30 to 0)");
static CVAR_DEFINE_AUTO(s_hrtf_room_decay, "1", FCVAR_ARCHIVE|FCVAR_FILTERABLE, "late room decay multiplier (0.5 to 2)");
static CVAR_DEFINE_AUTO(s_hrtf_room_wet_only, "0", FCVAR_FILTERABLE, "diagnostic-only isolated late reverberation");
static CVAR_DEFINE_AUTO(s_hrtf_room_local, "1", FCVAR_ARCHIVE|FCVAR_FILTERABLE, "send eligible player-owned world events to late room reverberation");
static CVAR_DEFINE_AUTO(s_hrtf_room_local_db, "-6", FCVAR_ARCHIVE|FCVAR_FILTERABLE, "local player room send trim in dB (-30 to 0)");

#define SA_REF_VOICES 96
#define SA_REF_PER_SOURCE 6 /* up to 3 selected, plus fading old paths */
#define SA_REF_EFFECT_BASE (2*MAX_CHANNELS)

typedef struct
{
    qboolean live;
    qboolean seen;
    qboolean room_dry;
    int tail_blocks;
    float direction[3];
    sa_occ_filter_t occlusion;
    qboolean occ_valid;
    double last_probe;
    float occ_listener[3],occ_source[3];
    float visibility;
    sa_occ_edge_t edge;
    qboolean dif_centre_clear;
    sa_dif_path_t dif_path;
    sa_occ_filter_t dif_filter;
    double last_dif_probe;
    float dif_listener[3],dif_source[3];
    qboolean dif_valid, dif_probed, dif_live;
    int dif_silent_blocks;
    float dif_worlddir[3], dif_direction[3];
    int ref_ids[SA_REF_PER_SOURCE]; /* pool index + 1 */
    qboolean ref_probed;
    double last_ref_probe;
    sa_ref_result_t ref_result;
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
typedef struct {
    int owner; /* channel index + 1, 0 = available */
    qboolean valid,live;
    int silent_blocks;
    sa_ref_path_t path;
    sa_occ_filter_t filter;
    sa_ref_delay_t delay;
    float worlddir[3],direction[3];
} hrtf_ref_t;
static hrtf_ref_t refs[SA_REF_VOICES];
/* O(1) reset of history cursors, even when the console suspends mixing. */
static sa_ref_history_t ref_history[MAX_CHANNELS];
static qboolean ref_available,ref_geometry;
static unsigned int ref_traces,ref_probes,ref_blocks;
static int ref_cursor;

/* One diffuse, listener-local late field for the audible spatial mixer.
 * Includes eligible legacy-panned player events. The send bus excludes raw music/voice, local UI, and discarded
 * channels when the diagnostic source is isolated. */
static sa_room_t room_fdn;
static sa_room_profile_t room_profile;
static qboolean room_active,room_probed;
static double room_last_probe,room_last_valid;
static vec3_t room_listener;
static float room_mix_last,room_decay_last;
static unsigned int room_probes,room_traces,room_blocks;
static unsigned int room_local_blocks[5];
static float room_local_weight;
static float room_send[SA_FRAME],room_left[SA_FRAME],room_right[SA_FRAME];
static portable_samplepair_t *room_dst;

void S_HRTF_RoomResetTail(void)
{
    if(room_fdn.initialized) SA_ROOM_Reset(&room_fdn);
}

static void S_HRTF_RoomClear(void)
{
    S_HRTF_RoomResetTail();
    room_active=room_probed=false;
    room_dst=NULL;
    memset(&room_profile,0,sizeof(room_profile));
}

static void S_HRTF_RoomSend(int i,portable_samplepair_t *dst,const float *signal,float weight)
{
    if(!room_active || !room_fdn.initialized || !dst || dst!=room_dst || voices[i].room_dry)
        return;
    for(int n=0;n<SA_FRAME;n++) room_send[n]+=weight*signal[n];
}


/* Keep engine categories explicit; the pure routing policy is tested
 * without any dependence on game data or names. CHAN_VOICE/STREAM,
 * static/global sounds and unknown channels are deliberately not mapped. */
static sa_room_event_t S_HRTF_RoomEvent(const channel_t *ch)
{
    switch(ch->entchannel)
    {
        case CHAN_WEAPON: return SA_ROOM_EVENT_WEAPON;
        case CHAN_BODY: return SA_ROOM_EVENT_BODY;
        case CHAN_ITEM: return SA_ROOM_EVENT_ITEM;
        case CHAN_AUTO: return SA_ROOM_EVENT_AUTO;
        default: return SA_ROOM_EVENT_OTHER;
    }
}

qboolean S_HRTF_RoomLocalEligible(int i,const channel_t *ch,const portable_samplepair_t *dst)
{
    if(!room_active || !room_fdn.initialized || s_hrtf_room_local.value<=0.0f ||
        !dst || dst!=room_dst)
        return false;
    return SA_ROOM_LocalEligible(snd.entnum>0 && ch->entnum==snd.entnum,i<NUM_AMBIENTS,
        (ch->flags & (FL_CHAN_LOCAL_SOUND|FL_CHAN_ROOM_DRY))!=0,ch->words!=NULL,S_Diag_Only(),
        S_HRTF_RoomEvent(ch),ch->dist_mult>0.0f)!=0;
}

/* The legacy resampler has already run exactly once into a clean scratch
 * block. Copy its integer contributions verbatim, and independently
 * fold them to the room send. No second source read or HRTF reposition. */
void S_HRTF_RoomLocalRender(const channel_t *ch,portable_samplepair_t *dst,
    const portable_samplepair_t *dry)
{
    const sa_room_event_t event=S_HRTF_RoomEvent(ch);
    for(int n=0;n<SA_FRAME;n++)
    {
        dst[n].left+=dry[n].left;
        dst[n].right+=dry[n].right;
        room_send[n]+=SA_ROOM_LocalSample(dry[n].left,dry[n].right,room_local_weight);
    }
    room_local_blocks[event]++;
}


static void S_HRTF_RefRelease(int idx)
{
    if(idx<0 || idx>=SA_REF_VOICES) return;
    if(refs[idx].live && ref_available) SA_Reset(SA_REF_EFFECT_BASE+idx);
    memset(&refs[idx],0,sizeof(refs[idx]));
}

static void S_HRTF_RefResetVoice(int i)
{
    for(int j=0;j<SA_REF_PER_SOURCE;j++)
    {
        if(voices[i].ref_ids[j]) S_HRTF_RefRelease(voices[i].ref_ids[j]-1);
        voices[i].ref_ids[j]=0;
    }
    SA_REF_ResetHistory(&ref_history[i]);
}

static int S_HRTF_RefHasSlots(const hrtf_voice_t *v)
{
    for(int j=0;j<SA_REF_PER_SOURCE;j++) if(v->ref_ids[j]) return 1;
    return 0;
}

void S_HRTF_Register(void)
{
    Cvar_RegisterVariable(&s_hrtf);
    Cvar_RegisterVariable(&s_hrtf_occlusion);
    Cvar_RegisterVariable(&s_hrtf_diffraction);
    Cvar_RegisterVariable(&s_hrtf_response);
    Cvar_RegisterVariable(&s_hrtf_edge_blend);
    Cvar_RegisterVariable(&s_hrtf_reflections);
    Cvar_RegisterVariable(&s_hrtf_reflect_db);
    Cvar_RegisterVariable(&s_hrtf_room);
    Cvar_RegisterVariable(&s_hrtf_room_db);
    Cvar_RegisterVariable(&s_hrtf_room_decay);
    Cvar_RegisterVariable(&s_hrtf_room_wet_only);
    Cvar_RegisterVariable(&s_hrtf_room_local);
    Cvar_RegisterVariable(&s_hrtf_room_local_db);
}

static void S_HRTF_ResetVoice(int i)
{
    if(voices[i].live || voices[i].tail_blocks)
        SA_Reset(i);
    if(voices[i].dif_live && dif_available) SA_Reset(MAX_CHANNELS+i);
    S_HRTF_RefResetVoice(i);
    memset(&voices[i], 0, sizeof(voices[i]));
}

void S_HRTF_Clear(void)
{
    for(int i=0; i<MAX_CHANNELS; ++i)
        S_HRTF_ResetVoice(i);
    occ_cursor = dif_cursor = ref_cursor = 0;
    S_HRTF_RoomClear();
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
        voices[i].tail_blocks = S_HRTF_RefHasSlots(&voices[i]) ?
            SA_REF_MAX_DELAY/SA_FRAME+4 : 4;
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
    int budget = 12,ray_budget=120;
    int start, last, old_hull;
    const qboolean edge=s_hrtf_edge_blend.value>0.0f;
    const qboolean fast=s_hrtf_response.value>=1.0f;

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

    /* Fast mode gives the diagnostic voice first claim on the same bounded
     * 12-bundle budget. Others remain new-first then round-robin. */
    for(int pass=(fast||edge)?-1:0; pass<2 && budget>0; ++pass)
    {
        for(int j=0; j<n && budget>0; ++j)
        {
            int i = (start+j) % n;
            channel_t *ch = &snd.channels[i];
            hrtf_voice_t *v = &voices[i];
            float dir[3], visibility;
            int gain;
            if(pass<0 && !S_Diag_IsSource(ch)) continue;
            if((pass == 0 && v->occ_valid) || (pass == 1 && !v->occ_valid))
                continue;
            if(!SA_OCC_ProbeDue(now,v->last_probe,v->occ_valid,fast,0.05,0.020,0.008,3.0f,
                snd.origin,ch->origin,v->occ_listener,v->occ_source)) continue;
            if(!ch->sfx || !ch->sfx->cache || (ch->leftvol<8 && ch->rightvol<8) ||
               !S_HRTF_Direction(i, ch, ch->sfx->cache, dir, &gain))
                continue;
            if(ray_budget<(edge?SA_OCC_EDGE_RAYS:SA_OCC_RAYS)) break;
            occ_ignore_ent = ch->entnum;
            if(edge)
            {
                const int refine=v->occ_valid && v->visibility>0.0f && v->visibility<1.0f;
                SA_OCC_EdgeVisibility(snd.origin,ch->origin,10.0f,refine,
                    S_HRTF_OccClearRay,pmove,&v->edge);
                visibility=v->edge.visibility;
                ray_budget-=v->edge.rays;
            }
            else
            {
                memset(&v->edge,0,sizeof(v->edge));
                visibility=SA_OCC_Visibility(snd.origin,ch->origin,6.0f,S_HRTF_OccClearRay,pmove);
                ray_budget-=SA_OCC_RAYS;
            }
            SA_OCC_SetVisibility(&v->occlusion, visibility, !v->live && !v->tail_blocks);
            v->visibility = visibility;
            v->occ_valid = true;
            v->last_probe = now;
            VectorCopy(snd.origin,v->occ_listener);
            VectorCopy(ch->origin,v->occ_source);
            occ_probes++;
            if(pass>=0) last = (i+1) % n;
            budget--;
            if(pass<0) break; /* at most one priority diagnostic voice */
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
    const qboolean edge=s_hrtf_edge_blend.value>0.0f;
    const qboolean fast=s_hrtf_response.value>=1.0f;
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
        if(!(edge && v->dif_centre_clear!=v->edge.centre_clear) &&
            !SA_OCC_ProbeDue(now,v->last_dif_probe,v->dif_probed,fast,
            v->dif_valid?0.075:0.15,v->dif_valid?0.035:0.060,0.016,6.0f,
            snd.origin,ch->origin,v->dif_listener,v->dif_source)) continue;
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
    const float *seed=edge && v->edge.centre_clear && v->edge.witness_valid ?
        v->edge.witness_offset : NULL;
    v->dif_valid=SA_DIF_FindEdge(snd.origin,ch->origin,seed,&v->dif_path,
        S_HRTF_DifTrace,pmove,SA_DIF_MAX_RAYS,&path);
    v->dif_centre_clear=v->edge.centre_clear;
    occ_ignore_ent=0;
    pmove->usehull=old_hull;
    if(v->dif_valid) v->dif_path=path; /* retain old direction during fade-out */
    v->last_dif_probe=now;
    VectorCopy(snd.origin,v->dif_listener);
    VectorCopy(ch->origin,v->dif_source);
    v->dif_probed=true;
    S_HRTF_DifGain(v);
    dif_probes++;
    dif_cursor=(selected+1)%n;
}

/* Reuse world-space brush normals from the prediction collision trace.
 * Entity info is stable across changes in the physent list. */
static int S_HRTF_RefTrace(const float from[3],const float to[3],sa_ref_hit_t *hit,void *user)
{
    playermove_t *pmove=user;
    vec3_t a,b;
    VectorCopy(from,a);VectorCopy(to,b);
    pmtrace_t tr=PM_PlayerTraceExt(pmove,a,b,PM_STUDIO_IGNORE|PM_CUSTOM_IGNORE,
        pmove->numphysent,pmove->physents,-1,S_HRTF_OccIgnore);
    ref_traces++;
    if(tr.startsolid || tr.allsolid || tr.fraction>=1.0f ||
        tr.ent<0 || tr.ent>=pmove->numphysent) return 0;
    VectorCopy(tr.endpos,hit->point);
    VectorCopy(tr.plane.normal,hit->normal);
    hit->entity=pmove->physents[tr.ent].info;
    return 1;
}

static void S_HRTF_RefGain(hrtf_ref_t *r,float mix)
{
    float gain[3]={0,0,0};
    if(r->valid)
        for(int k=0;k<3;k++) gain[k]=r->path.gain[k]*mix;
    SA_OCC_SetGains(&r->filter,gain,0);
}

static void S_HRTF_RefFadeVoice(hrtf_voice_t *v)
{
    for(int j=0;j<SA_REF_PER_SOURCE;j++) if(v->ref_ids[j])
    {
        hrtf_ref_t *r=&refs[v->ref_ids[j]-1];
        r->valid=false;
        S_HRTF_RefGain(r,0);
    }
}

static void S_HRTF_RefAssign(int i,const sa_ref_result_t *result,float mix)
{
    hrtf_voice_t *v=&voices[i];
    int chosen[SA_REF_PER_SOURCE]={0};
    for(int k=0;k<result->count;k++)
    {
        const sa_ref_path_t *p=&result->paths[k];
        int target=-1,empty=-1;
        for(int j=0;j<SA_REF_PER_SOURCE;j++)
        {
            if(!v->ref_ids[j]) { if(empty<0) empty=j;continue; }
            if(!chosen[j] && SA_REF_SamePlane(&refs[v->ref_ids[j]-1].path,p))
            {target=j;break;}
        }
        if(target<0 && empty>=0)
        {
            for(int j=0;j<SA_REF_VOICES;j++) if(!refs[j].owner)
            {
                target=empty;
                v->ref_ids[target]=j+1;
                refs[j].owner=i+1;
                break;
            }
        }
        if(target<0) continue; /* pool bounded; never steal a live path */
        hrtf_ref_t *r=&refs[v->ref_ids[target]-1];
        chosen[target]=1;
        if(!r->filter.initialized && v->live)
        {
            const float silence[3]={0,0,0};
            SA_OCC_SetGains(&r->filter,silence,1);
        }
        r->path=*p;
        r->valid=true;
        SA_REF_SetDelay(&r->delay,p->delay_samples,!r->live);
        S_HRTF_RefGain(r,mix);
    }
    /* Preserve old effect and delay taps while the path fades out. */
    for(int j=0;j<SA_REF_PER_SOURCE;j++) if(v->ref_ids[j] && !chosen[j])
    {
        hrtf_ref_t *r=&refs[v->ref_ids[j]-1];
        r->valid=false;
        S_HRTF_RefGain(r,0);
    }
}

static void S_HRTF_RefUpdate(void)
{
    const double now=host.realtime;
    playermove_t *pmove=clgame.pmove;
    const float mix=powf(10.0f,bound(-30.0f,s_hrtf_reflect_db.value,-6.0f)/20.0f);
    int n=bound(0,snd.total_channels,MAX_CHANNELS),selected=-1;
    ref_geometry=ref_available && active && s_hrtf_reflections.value>0.0f &&
        CL_IsInGame() && !cl.paused && cls.key_dest!=key_menu && !cl.background &&
        cl.worldmodel && pmove && pmove->numphysent>0 && pmove->physents[0].model==cl.worldmodel;
    for(int i=0;i<MAX_CHANNELS;i++)
    {
        hrtf_voice_t *v=&voices[i];
        channel_t *ch=&snd.channels[i];
        /* A natural end preserves the already queued delayed samples. */
        if(ref_geometry && !ch->sfx && v->tail_blocks) continue;
        if(!ref_geometry || !ch->sfx || (S_Diag_Only() && !S_Diag_IsSource(ch)) ||
            (ch->leftvol<8 && ch->rightvol<8))
        {v->ref_probed=false;S_HRTF_RefFadeVoice(v);continue;}
        if(now<v->last_ref_probe || now-v->last_ref_probe>0.35)
        {S_HRTF_RefFadeVoice(v);continue;}
        for(int j=0;j<SA_REF_PER_SOURCE;j++) if(v->ref_ids[j])
            S_HRTF_RefGain(&refs[v->ref_ids[j]-1],mix);
    }
    if(!ref_geometry || n<=0) return;
    /* One bounded search per update; diagnostics first, then round-robin.
     * Geometry selection is independent of camera orientation. */
    for(int pass=0;pass<2 && selected<0;pass++)
      for(int j=0;j<n;j++)
      {
        int i=(ref_cursor+j)%n;
        hrtf_voice_t *v=&voices[i];
        channel_t *ch=&snd.channels[i];
        float dir[3];int gain;
        if((pass==0 || S_Diag_Only()) && !S_Diag_IsSource(ch)) continue;
        if(!ch->sfx || !ch->sfx->cache || (ch->leftvol<8 && ch->rightvol<8) ||
            !S_HRTF_Direction(i,ch,ch->sfx->cache,dir,&gain)) continue;
        if(v->ref_probed && now>=v->last_ref_probe &&
            now-v->last_ref_probe<(v->ref_result.count?0.08:0.15)) continue;
        selected=i;break;
      }
    if(selected<0) return;
    channel_t *ch=&snd.channels[selected];
    hrtf_voice_t *v=&voices[selected];
    int old_hull=pmove->usehull;
    pmove->usehull=2;occ_ignore_ent=ch->entnum;
    SA_REF_Find(snd.origin,ch->origin,&v->ref_result,S_HRTF_RefTrace,pmove,
        SA_REF_MAX_RAYS,&v->ref_result);
    occ_ignore_ent=0;pmove->usehull=old_hull;
    v->ref_probed=true;v->last_ref_probe=now;
    S_HRTF_RefAssign(selected,&v->ref_result,mix);
    ref_probes++;ref_cursor=(selected+1)%n;
}

/* Same point-hull collision geometry as early arrivals, with independent
 * statistics and a listener-only 26-ray probe at bounded intervals. */
static float S_HRTF_RoomTrace(const float from[3],const float to[3],void *user)
{
    playermove_t *pmove=user;
    vec3_t a,b;
    VectorCopy(from,a);VectorCopy(to,b);
    pmtrace_t tr=PM_PlayerTraceExt(pmove,a,b,PM_STUDIO_IGNORE|PM_CUSTOM_IGNORE,
        pmove->numphysent,pmove->physents,-1,S_HRTF_OccIgnore);
    room_traces++;
    return tr.startsolid || tr.allsolid ? 0.0f : tr.fraction;
}

static void S_HRTF_RoomUpdate(void)
{
    playermove_t *pmove=clgame.pmove;
    const double now=host.realtime;
    const qboolean enabled=active && s_hrtf_room.value>0.0f &&
        CL_IsInGame() && !cl.paused && cls.key_dest!=key_menu && !cl.background &&
        cl.local.waterlevel<=2 && cl.worldmodel && pmove && pmove->numphysent>0 &&
        pmove->physents[0].model==cl.worldmodel;
    if(!enabled)
    {
        if(room_active) SX_DiagResetTail();
        if(room_active || room_probed) S_HRTF_RoomClear();
        return;
    }
    vec3_t move;
    VectorSubtract(snd.origin,room_listener,move);
    const double age=now-room_last_probe;
    qboolean updated=false;
    if(!room_probed || age<0 || age>=.125 || (age>=.06 && VectorLength(move)>=48))
    {
        sa_room_profile_t profile;
        int old_hull=pmove->usehull;
        pmove->usehull=2;occ_ignore_ent=0;
        int valid=SA_ROOM_Estimate(snd.origin,S_HRTF_RoomTrace,pmove,&profile);
        pmove->usehull=old_hull;
        room_probed=true;room_last_probe=now;
        room_probes++;
        VectorCopy(snd.origin,room_listener);
        if(valid)
        {
            room_profile=profile;
            room_last_valid=now;
            updated=true;
        }
    }
    if(!room_profile.valid || now<room_last_valid || now-room_last_valid>.5)
    {
        if(room_active) SX_DiagResetTail();
        room_active=false;
        return; /* no valid room: keep the user's legacy DSP setting */
    }
    if(!room_active)
    {
        /* Avoid a stale original DSP tail on A/B switches. Does not alter
         * room_type or room_off; the legacy DSP remains available. */
        SX_DiagResetTail();
        room_active=true;
    }
    room_local_weight=SA_ROOM_LocalWeight(s_hrtf_room_local_db.value);
    if(updated || !room_fdn.initialized || room_mix_last!=s_hrtf_room_db.value ||
        room_decay_last!=s_hrtf_room_decay.value)
    {
        room_mix_last=s_hrtf_room_db.value;room_decay_last=s_hrtf_room_decay.value;
        SA_ROOM_SetProfile(&room_fdn,&room_profile,room_mix_last,room_decay_last);
    }
}

qboolean S_HRTF_RoomActive(void)
{
    return room_active;
}

static void S_HRTF_RoomInfo(void)
{
    if(!room_active)
    {
        Con_Printf("Room: %s (legacy DSP setting retained)\n",s_hrtf_room.value<=0.0f?"off":"waiting for valid 3D geometry");
        return;
    }
    Con_Printf("Room: diffuse late field; %d/%d hits, %.0f%% enclosure, mean hit %.1f m\n",
        room_profile.hits,room_profile.rays,100.0f*room_profile.enclosure,room_profile.mean_m);
    Con_Printf("  Probe spans X/Y/Z %.1f/%.1f/%.1f m (range capped); RT60 L/M/H %.2f/%.2f/%.2f s\n",
        room_profile.span_m[0],room_profile.span_m[1],room_profile.span_m[2],
        bound(.15f,room_profile.rt60[0]*bound(.5f,s_hrtf_room_decay.value,2.0f),5.0f),
        bound(.15f,room_profile.rt60[1]*bound(.5f,s_hrtf_room_decay.value,2.0f),5.0f),
        bound(.15f,room_profile.rt60[2]*bound(.5f,s_hrtf_room_decay.value,2.0f),5.0f));
    Con_Printf("  Late mix %.1f dB, room strength %.2f, %u probes, %u traces, %u blocks; legacy DSP bypassed\n",
        s_hrtf_room_db.value,room_profile.wet,room_probes,room_traces,room_blocks);
    Con_Printf("  Player room sends: %s, trim %.1f dB; cumulative source blocks weapon %u, body %u, item %u, auto %u\n",
        s_hrtf_room_local.value>0.0f?"on":"off",bound(-30.0f,s_hrtf_room_local_db.value,0.0f),
        room_local_blocks[SA_ROOM_EVENT_WEAPON],room_local_blocks[SA_ROOM_EVENT_BODY],
        room_local_blocks[SA_ROOM_EVENT_ITEM],room_local_blocks[SA_ROOM_EVENT_AUTO]);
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
        if(room_active) SX_DiagResetTail();
        if(active) S_HRTF_Clear();
        active = false;
        occ_geometry = ref_geometry = false;
        attempted = false; /* toggling off/on retries a missing DLL */
        return;
    }
    if(!ready && !attempted)
    {
        attempted = true;
        /* A separate binaural effect per secondary arrival. Fall back to
         * the original direct-only allocation if the larger pool fails. */
        ref_available = SA_Open(NULL, snd.format.speed, SA_REF_EFFECT_BASE+SA_REF_VOICES);
        dif_available = ref_available || SA_Open(NULL, snd.format.speed, 2*MAX_CHANNELS);
        ready = dif_available || SA_Open(NULL, snd.format.speed, MAX_CHANNELS);
        if(ready && !ref_available)
            Con_Printf("HRTF: reflection effect pool unavailable; reflections disabled\n");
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
    S_HRTF_RefUpdate();
    S_HRTF_RoomUpdate();
}

qboolean S_HRTF_Active(void)
{
    return active;
}

void S_HRTF_Info(void)
{
    Con_Printf("Acoustic response mode: %d (0 baseline, 1 faster probes, 2 faster gain too)\n",(int)bound(0.0f,s_hrtf_response.value,2.0f));
    Con_Printf("HRTF: %s, %u source blocks rendered\n",
        active ? "active" : (s_hrtf.value > 0.0f ? SA_Error() : "off"), rendered_blocks);
    Con_Printf("Edge blend: %s\n",s_hrtf_edge_blend.value>0.0f?"adaptive visibility and matched diffraction gain":"original five-ray visibility");
    S_HRTF_RoomInfo();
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
    int ref_used=0,ref_valid=0;
    for(int j=0;j<SA_REF_VOICES;j++) if(refs[j].owner) {ref_used++;if(refs[j].valid) ref_valid++;}
    Con_Printf("Reflections: %s; %d verified arrivals, %d/%d slots, %u probes, %u traces, %u blocks\n",
        !ref_available?"unavailable":s_hrtf_reflections.value<=0?"off":!ref_geometry?"waiting for world":"active",
        ref_valid,ref_used,SA_REF_VOICES,ref_probes,ref_traces,ref_blocks);
}

void S_HRTF_InfoSource(const channel_t *ch)
{
    const int i = ch - snd.channels;
    if(i < 0 || i >= MAX_CHANNELS) return;
    const hrtf_voice_t *v = &voices[i];
    Con_Printf("  HRTF: %s\n", active && v->live ? "rendering" : "not rendering");
    S_HRTF_RoomInfo();
    if(v->occ_valid && occ_geometry)
    {
        Con_Printf("  Direct path %.0f%% clear; gain L/M/H %.3f/%.3f/%.3f (target %.3f/%.3f/%.3f)\n",
            100.0f*v->visibility, v->occlusion.gain[0], v->occlusion.gain[1], v->occlusion.gain[2],
            v->occlusion.target[0], v->occlusion.target[1], v->occlusion.target[2]);
        if(s_hrtf_edge_blend.value>0.0f)
            Con_Printf("  Edge blend: %d rays, centre %s, peripheral seed %s\n",
                v->edge.rays,v->edge.centre_clear?"clear":"obstructed",v->edge.witness_valid?"yes":"no");
        vec3_t motion;
        VectorSubtract(snd.origin,v->occ_listener,motion);
        Con_Printf("  Response %d; direct probe age %.1f ms, listener moved %.1f units since probe\n",
            (int)bound(0.0f,s_hrtf_response.value,2.0f),
            1000.0*Q_max(0.0,host.realtime-v->last_probe),VectorLength(motion));
    }
    else
        Con_Printf("  No current occlusion probe (off, out of range or waiting for geometry).\n");
    if(v->dif_valid)
    {
        const sa_dif_path_t *p=&v->dif_path;
        Con_Printf("  Diffraction probe age %.1f ms\n",1000.0*Q_max(0.0,host.realtime-v->last_dif_probe));
        Con_Printf("  Diffraction: %d bend(s), path %.1f, extra %.1f, first arrival (%.1f %.1f %.1f)\n",
            p->bends,p->length,p->excess,p->points[0][0],p->points[0][1],p->points[0][2]);
        Con_Printf("  Secondary gain L/M/H %.3f/%.3f/%.3f (target %.3f/%.3f/%.3f)\n",
            v->dif_filter.gain[0],v->dif_filter.gain[1],v->dif_filter.gain[2],
            v->dif_filter.target[0],v->dif_filter.target[1],v->dif_filter.target[2]);
    }
    else Con_Printf("  Diffraction: %s\n",s_hrtf_diffraction.value<=0?"off":!dif_available?"effect pool unavailable":"no verified path");
    if(v->ref_probed) Con_Printf("  Reflection probe age %.1f ms\n",1000.0*Q_max(0.0,host.realtime-v->last_ref_probe));
    int found=0;
    for(int j=0;j<SA_REF_PER_SOURCE;j++) if(v->ref_ids[j])
    {
        const hrtf_ref_t *r=&refs[v->ref_ids[j]-1];
        if(!r->valid) continue;
        found++;
        Con_Printf("  Reflection %d: %.1f ms extra, point (%.1f %.1f %.1f), patch %.0f%%, gain %.3f/%.3f/%.3f\n",
            found,r->path.delay_samples/44.1f,r->path.point[0],r->path.point[1],r->path.point[2],
            100.0f*r->path.coverage,r->filter.target[0],r->filter.target[1],r->filter.target[2]);
    }
    if(!found) Con_Printf("  Reflections: %s\n",s_hrtf_reflections.value<=0?"off":!ref_available?"effect pool unavailable":"no verified arrival");
}

void S_HRTF_Shutdown(void)
{
    S_HRTF_Clear();
    SA_Close();
    attempted = ready = active = false;
    rendered_blocks = occ_probes = occ_traces = 0;
    occ_geometry = dif_available = ref_geometry = ref_available = false;
    ref_traces = ref_probes = ref_blocks = 0;
    dif_traces = dif_probes = dif_blocks = 0;
    room_traces = room_probes = room_blocks = 0;
    memset(room_local_blocks,0,sizeof(room_local_blocks));
}

static void S_HRTF_Add(portable_samplepair_t *dst)
{
    if(room_active && dst==room_dst && S_Diag_Only() && s_hrtf_room_wet_only.value>0.0f)
        return; /* only isolated diagnostics may solo the late field */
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
    if(s_hrtf_edge_blend.value>0.0f && (v->dif_valid || (v->occ_valid && v->visibility>=0.999f)))
        SA_OCC_ApplyComplementary(f,mono,SA_FRAME,s_hrtf_response.value>=2.0f);
    else
        SA_OCC_ApplyResponse(f,mono,SA_FRAME,s_hrtf_response.value>=2.0f);
    S_HRTF_RoomSend(i,dst,mono,.75f);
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

static void S_HRTF_RefRender(int i,portable_samplepair_t *dst,const portable_samplepair_t *dry)
{
    hrtf_voice_t *v=&voices[i];
    sa_ref_history_t *h=&ref_history[i];
    if(!ref_available) return;
    if(!S_HRTF_RefHasSlots(v) && s_hrtf_reflections.value<=0.0f)
    {SA_REF_ResetHistory(h);return;}
    if(dry) for(int n=0;n<SA_FRAME;n++) mono[n]=dry[n].left/32768.0f;
    SA_REF_Push(h,dry?mono:NULL,SA_FRAME);
    for(int j=0;j<SA_REF_PER_SOURCE;j++) if(v->ref_ids[j])
    {
        int idx=v->ref_ids[j]-1;
        hrtf_ref_t *r=&refs[idx];
        if(!r->live && !r->valid && r->filter.gain[0]<=0.0001f)
        {S_HRTF_RefRelease(idx);v->ref_ids[j]=0;continue;}
        if(!r->live)
        {SA_Reset(SA_REF_EFFECT_BASE+idx);r->live=true;r->silent_blocks=0;VectorClear(r->worlddir);}
        vec3_t d,local;
        VectorSubtract(r->path.point,snd.origin,d);
        if(VectorNormalizeLength(d)>0.01f)
        {
            if(VectorNormalizeLength(r->worlddir)<0.01f) VectorCopy(d,r->worlddir);
            else
            {
                for(int k=0;k<3;k++) local[k]=0.865f*r->worlddir[k]+0.135f*d[k];
                if(VectorNormalizeLength(local)>0.01f) VectorCopy(local,r->worlddir);
                else VectorCopy(d,r->worlddir);
            }
        }
        local[0]=DotProduct(r->worlddir,snd.right);
        local[1]=DotProduct(r->worlddir,snd.up);
        local[2]=-DotProduct(r->worlddir,snd.forward);
        if(VectorNormalizeLength(local)>0.9f) VectorCopy(local,r->direction);
        else VectorCopy(v->direction,r->direction);
        SA_REF_Read(h,&r->delay,mono,SA_FRAME);
        SA_OCC_Apply(&r->filter,mono,SA_FRAME);
        S_HRTF_RoomSend(i,dst,mono,.25f);
        SA_Apply(SA_REF_EFFECT_BASE+idx,r->direction,mono,left,right);
        if(dst) S_HRTF_Add(dst);
        ref_blocks++;
        if(!r->valid && r->filter.target[0]<=0.0001f && r->filter.gain[0]<=0.0001f)
        {
            if(++r->silent_blocks>=4)
            {S_HRTF_RefRelease(idx);v->ref_ids[j]=0;}
        }
        else r->silent_blocks=0;
    }
}

void S_HRTF_BeginBlock(portable_samplepair_t *dst)
{
    room_dst=dst;
    if(room_active) memset(room_send,0,sizeof(room_send));
    for(int i=0; i<MAX_CHANNELS; ++i)
    {
        hrtf_voice_t *v = &voices[i];
        v->seen = false;
        if(v->tail_blocks && !snd.channels[i].sfx)
        {
            /* SDK 4.8.1 standalone verification found GetTail could return
             * zero for a late-frame impulse; zero-input Apply drains it. */
            memset(mono, 0, sizeof(mono));
            SA_OCC_ApplyResponse(&v->occlusion, mono, SA_FRAME, s_hrtf_response.value>=2.0f);
            SA_Apply(i, v->direction, mono, left, right);
            if(!S_Diag_Only()) S_HRTF_Add(dst);
            S_HRTF_DifRender(i,S_Diag_Only()?NULL:dst,NULL);
            S_HRTF_RefRender(i,S_Diag_Only()?NULL:dst,NULL);
            if(!--v->tail_blocks)
            {
                SA_Reset(i);
                if(v->dif_live) SA_Reset(MAX_CHANNELS+i);
                v->dif_live=false;
                S_HRTF_RefResetVoice(i);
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
    if(room_active && room_fdn.initialized && room_dst)
    {
        /* No delay or processing on the dry bus. Continue with zero send
         * to drain the tail after the originating channels finish. */
        SA_ROOM_Apply(&room_fdn,room_send,room_left,room_right,SA_FRAME);
        for(int n=0;n<SA_FRAME;n++)
        {
            room_dst[n].left+=(int)(bound(-4.0f,room_left[n],4.0f)*32768.0f);
            room_dst[n].right+=(int)(bound(-4.0f,room_right[n],4.0f)*32768.0f);
        }
        room_blocks++;
    }
    room_dst=NULL;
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
    v->room_dry=(snd.channels[i].flags & (FL_CHAN_LOCAL_SOUND|FL_CHAN_ROOM_DRY))!=0;
    if(!v->live) SA_Reset(i);
    for(int n=0; n<SA_FRAME; ++n)
        mono[n] = dry[n].left / 32768.0f;
    SA_OCC_ApplyResponse(&v->occlusion, mono, SA_FRAME, s_hrtf_response.value>=2.0f);
    S_HRTF_RoomSend(i,dst,mono,1.0f);
    SA_Apply(i, dir, mono, left, right);
    S_HRTF_Add(dst);
    VectorCopy(dir, v->direction);
    S_HRTF_DifRender(i,dst,dry);
    S_HRTF_RefRender(i,dst,dry);
    v->live = true;
    v->seen = true;
    v->tail_blocks = 0;
    rendered_blocks++;
}




