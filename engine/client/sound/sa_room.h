/* Original listener-local room estimator and diffuse stereo FDN.
 * GPL-3.0-or-later. Fixed 44.1 kHz, no allocation or moving delay taps. */
#ifndef SA_ROOM_H
#define SA_ROOM_H

#define SA_ROOM_RATE 44100
#define SA_ROOM_RAYS 26
#define SA_ROOM_RANGE 2048.0f
#define SA_ROOM_LINES 8
#define SA_ROOM_MAX_DELAY 3163
#define SA_ROOM_APS 3
#define SA_ROOM_AP_MAX 751

typedef float (*sa_room_trace_fn)(const float a[3],const float b[3],void *user);
typedef struct {
    float enclosure, mean_m, span_m[3]; /* axial spans are range-capped */
    float rt60[3]; /* low, middle, high band nominal decay times */
    float wet;
    int rays, hits, valid;
} sa_room_profile_t;

/* A bounded, rotation-independent point probe. Geometry is not a material
 * map: the default spectral absorption and scale are deliberate heuristics. */
int SA_ROOM_Estimate(const float listener[3],sa_room_trace_fn trace,void *user,
    sa_room_profile_t *out);

typedef struct {
    float line[SA_ROOM_LINES][SA_ROOM_MAX_DELAY];
    float ap[SA_ROOM_APS][SA_ROOM_AP_MAX];
    int pos[SA_ROOM_LINES], ap_pos[SA_ROOM_APS];
    float lp_lo[SA_ROOM_LINES], lp_hi[SA_ROOM_LINES];
    float gain[SA_ROOM_LINES][3], target_gain[SA_ROOM_LINES][3];
    float wet, target_wet;
    int initialized;
} sa_room_t;

void SA_ROOM_Reset(sa_room_t *r);
/* Set targets outside the sample loop; 300 ms coefficient interpolation,
 * fixed delay lengths, and a decay-normalized wet gain. */
void SA_ROOM_SetProfile(sa_room_t *r,const sa_room_profile_t *p,float mix_db,float decay_scale);
/* Wet output ONLY. Mono input may be NULL to drain the tail. */
void SA_ROOM_Apply(sa_room_t *r,const float *input,float *left,float *right,int count);

/* Explicit policy for legacy-panned listener-owned effects. Engine channel
 * IDs are mapped by the adapter, never inferred from asset names. */
typedef enum {
    SA_ROOM_EVENT_OTHER=0, SA_ROOM_EVENT_WEAPON, SA_ROOM_EVENT_BODY,
    SA_ROOM_EVENT_ITEM, SA_ROOM_EVENT_AUTO
} sa_room_event_t;
int SA_ROOM_LocalEligible(int listener_owned,int reserved_ambient,int explicit_local,
    int sentence,int isolated,sa_room_event_t event,int attenuated);
float SA_ROOM_LocalWeight(float db);
float SA_ROOM_LocalSample(int left,int right,float weight);

#endif
