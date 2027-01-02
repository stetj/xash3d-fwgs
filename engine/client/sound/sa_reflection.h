/* Original first-order acoustic reflection search and delay taps. GPL-3.0-or-later. */
#ifndef SA_REFLECTION_H
#define SA_REFLECTION_H
#define SA_REF_MAX_PATHS 3
#define SA_REF_MAX_RAYS 112
#define SA_REF_HISTORY_SIZE 8192
#define SA_REF_MAX_DELAY 4096
#define SA_REF_DELAY_FADE 1323 /* 30 ms at 44.1 kHz */
typedef struct {
    float point[3], normal[3];
    int entity;
} sa_ref_hit_t;
/* Return first solid front-facing hit in world coordinates, or zero. */
typedef int (*sa_ref_trace_fn)(const float a[3],const float b[3],sa_ref_hit_t *hit,void *user);
typedef struct {
    float point[3], normal[3], plane, length, excess, delay_samples;
    float gain[3], coverage;
    int entity;
} sa_ref_path_t;
typedef struct {
    int count, rays;
    sa_ref_path_t paths[SA_REF_MAX_PATHS];
} sa_ref_result_t;
int SA_REF_SamePlane(const sa_ref_path_t *a,const sa_ref_path_t *b);
/* Discover nearby planes; verify finite specular point from both endpoints
 * and its local surface patch; select a stable set of up to three paths. */
void SA_REF_Find(const float listener[3],const float source[3],
    const sa_ref_result_t *previous,sa_ref_trace_fn trace,void *user,
    int max_rays,sa_ref_result_t *out);
/* Shared, dry (distance-attenuated) mono history. Reset is O(1).
 * Push one block, then read any number of independent delayed arrivals. */
typedef struct { float data[SA_REF_HISTORY_SIZE]; unsigned write, available; } sa_ref_history_t;
typedef struct { float from,to,requested; int progress,initialized; } sa_ref_delay_t;
void SA_REF_ResetHistory(sa_ref_history_t *h);
void SA_REF_Push(sa_ref_history_t *h,const float *input,int count);
void SA_REF_SetDelay(sa_ref_delay_t *d,float samples,int immediate);
void SA_REF_Read(const sa_ref_history_t *h,sa_ref_delay_t *d,float *out,int count);
#endif
