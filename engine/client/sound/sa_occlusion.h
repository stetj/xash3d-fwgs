/* Standalone three-band direct-path occlusion model. GPL-3.0-or-later. */
#ifndef SA_OCCLUSION_H
#define SA_OCCLUSION_H

#define SA_OCC_RAYS 5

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

/* Visibility 0=fully blocked, 1=unblocked. A new voice can start at its
 * measured gain; subsequent changes slew sample by sample at 44.1 kHz. */
void SA_OCC_SetVisibility(sa_occ_filter_t *state, float visibility, int immediate);
void SA_OCC_SetGains(sa_occ_filter_t *state, const float gain[3], int immediate);
void SA_OCC_Apply(sa_occ_filter_t *state, float *samples, int count);

#endif

