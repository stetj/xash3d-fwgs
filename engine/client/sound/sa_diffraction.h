/* Original bounded acoustic path search. GPL-3.0-or-later. */
#ifndef SA_DIFFRACTION_H
#define SA_DIFFRACTION_H
#define SA_DIF_MAX_RAYS 128
/* Point trace: fraction in [0,1], 1 means clear, 0 includes startsolid. */
typedef float (*sa_dif_trace_fn)(const float a[3], const float b[3], void *user);
typedef struct {
    int bends;
    float points[2][3];
    float length, excess, angle;
    float gain[3];
    int rays;
} sa_dif_path_t;
/* Search nearby clear one/two-waypoint routes, rechecking previous paths.
 * All segments must be clear. At most max_rays point traces; zero on failure.
 * Units and attenuation are heuristic; not a wave solver. */
int SA_DIF_Find(const float listener[3], const float source[3],
    const sa_dif_path_t *previous, sa_dif_trace_fn trace, void *user,
    int max_rays, sa_dif_path_t *result);
/* When centre is clear but a peripheral ray was obstructed, use that
 * offset as a re-traced seed only. All candidate legs still use the real
 * source/listener positions. NULL preserves previous behavior. */
int SA_DIF_FindEdge(const float listener[3],const float source[3],const float *edge_offset,
    const sa_dif_path_t *previous,sa_dif_trace_fn trace,void *user,int max_rays,sa_dif_path_t *result);
#endif

