/* Standalone three-band direct-path occlusion model. GPL-3.0-or-later. */
#ifndef SA_OCCLUSION_H
#define SA_OCCLUSION_H

#define SA_OCC_RAYS 5
#define SA_OCC_EDGE_RAYS 17

typedef int (*sa_occ_clear_ray_fn)(const float from[3], const float to[3], void *user);

typedef struct
{
    float gain[3], target[3];
    float low1, low2, high1, high2;
    int initialized;
} sa_occ_filter_t;

/* Centre ray plus four parallel radial offsets in world space (no head
 * orientation dependence). Returns a weighted geometric clear fraction. */
float SA_OCC_Visibility(const float listener[3], const float source[3],
    float radius, sa_occ_clear_ray_fn trace, void *user);

typedef struct {
    float visibility;
    float witness_offset[3]; /* a blocked peripheral ray, when centre is clear */
    int centre_clear,witness_valid,rays;
} sa_occ_edge_t;
/* Five sentinel rays; add twelve distributed disk samples in the edge
 * region. Witness is only a search seed and must be re-traced. */
void SA_OCC_EdgeVisibility(const float listener[3],const float source[3],
    float radius,int refine,sa_occ_clear_ray_fn trace,void *user,sa_occ_edge_t *out);

/* Visibility 0=fully blocked, 1=unblocked. A new voice can start at its
 * measured gain; subsequent changes slew sample by sample at 44.1 kHz. */
void SA_OCC_SetVisibility(sa_occ_filter_t *state, float visibility, int immediate);
void SA_OCC_SetGains(sa_occ_filter_t *state, const float gain[3], int immediate);
/* Legacy response remains the default API. Fast mode changes only the
 * sample-domain envelope, not the band gains or crossover frequencies. */
void SA_OCC_ApplyResponse(sa_occ_filter_t *state, float *samples, int count, int fast);
void SA_OCC_Apply(sa_occ_filter_t *state, float *samples, int count);
/* Use the opposite attack/release constants for the complementary
 * diffraction component while a verified edge path is present. */
void SA_OCC_ApplyComplementary(sa_occ_filter_t *state,float *samples,int count,int fast);
/* Bounded refresh policy: periodic refresh, with optional earlier motion
 * refresh after a minimum interval. Distances are in world units. */
int SA_OCC_ProbeDue(double now,double last,int valid,int fast,
    double slow_interval,double fast_interval,double min_interval,float motion_threshold,
    const float listener[3],const float source[3],const float old_listener[3],const float old_source[3]);

#endif



