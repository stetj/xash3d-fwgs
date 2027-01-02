/* Standalone three-band direct-path occlusion model. GPL-3.0-or-later.
 * Heuristic transmission, not material/thickness reconstruction or diffraction.
 * No engine/game data or runtime allocation. */
#include "sa_occlusion.h"
#include <math.h>
#include <string.h>

static float SA_OCC_Length(const float v[3])
{
    return sqrtf(v[0]*v[0] + v[1]*v[1] + v[2]*v[2]);
}

float SA_OCC_Visibility(const float listener[3], const float source[3],
    float radius, sa_occ_clear_ray_fn trace, void *user)
{
    float dir[3], side[3], up[3], end[3], a[3], b[3];
    float dist, len, clear = 0.0f;
    for(int k=0; k<3; ++k) dir[k] = source[k] - listener[k];
    dist = SA_OCC_Length(dir);
    if(!(dist > 0.01f) || !trace)
        return 1.0f;
    for(int k=0; k<3; ++k) dir[k] /= dist;
    /* Shorten the endpoint by <=2 units to avoid a wall-mounted source
     * being classified as behind its mounting plane due to trace epsilon. */
    for(int k=0; k<3; ++k)
        end[k] = source[k] - dir[k] * fminf(2.0f, 0.1f*dist);
    /* Build a deterministic basis from world axes, never head rotation. */
    if(fabsf(dir[2]) < 0.95f)
    {
        side[0] = -dir[1]; side[1] = dir[0]; side[2] = 0.0f;
    }
    else
    {
        side[0] = 0.0f; side[1] = -dir[2]; side[2] = dir[1];
    }
    len = SA_OCC_Length(side);
    for(int k=0; k<3; ++k) side[k] /= len;
    up[0] = dir[1]*side[2] - dir[2]*side[1];
    up[1] = dir[2]*side[0] - dir[0]*side[2];
    up[2] = dir[0]*side[1] - dir[1]*side[0];
    if(trace(listener, end, user))
        clear += 2.0f;
    /* A finite but deliberately small footprint prevents narrow obstacles
     * from switching the full source abruptly. Keep offsets modest for
     * very near sources and at walls. */
    radius = fminf(fmaxf(0.0f, radius), 0.2f*dist);
    for(int ray=0; ray<4; ++ray)
    {
        const float *axis = ray < 2 ? side : up;
        float scale = (ray & 1) ? -radius : radius;
        for(int k=0; k<3; ++k)
        {
            a[k] = listener[k] + axis[k]*scale;
            b[k] = end[k] + axis[k]*scale;
        }
        if(trace(a, b, user))
            clear += 1.0f;
    }
    return clear / 6.0f;
}

void SA_OCC_EdgeVisibility(const float listener[3],const float source[3],
    float radius,int refine,sa_occ_clear_ray_fn trace,void *user,sa_occ_edge_t *out)
{
    static const float disk[16][2]={{1,0},{-1,0},{0,1},{0,-1},
        {0.1866185f,0.0597790f}, {-0.3082822f,0.1419932f}, {0.1696402f,-0.4040077f}, {0.1748981f,0.4880683f}, {-0.5200600f,-0.2741124f}, {0.6286511f,-0.1649175f}, {-0.3828248f,0.5938394f}, {-0.1276650f,-0.7481321f}, {0.6382082f,0.4954698f}, {-0.8513325f,0.0695201f}, {0.6105889f,-0.6584688f}, {-0.0056932f,0.9397700f}};
    float dir[3],side[3],up[3],end[3],a[3],b[3],offset[3];
    float dist,len,best=2.0f;
    int clear=0;
    memset(out,0,sizeof(*out));
    out->visibility=1;out->centre_clear=1;
    for(int k=0;k<3;k++) dir[k]=source[k]-listener[k];
    dist=SA_OCC_Length(dir);
    if(!(dist>0.01f)||!trace) return;
    for(int k=0;k<3;k++) {
        dir[k]/=dist;
        end[k]=source[k]-dir[k]*fminf(2.0f,0.1f*dist);
    }
    if(fabsf(dir[2])<0.95f) {side[0]=-dir[1];side[1]=dir[0];side[2]=0;}
    else {side[0]=0;side[1]=-dir[2];side[2]=dir[1];}
    len=SA_OCC_Length(side);
    for(int k=0;k<3;k++) side[k]/=len;
    up[0]=dir[1]*side[2]-dir[2]*side[1];
    up[1]=dir[2]*side[0]-dir[0]*side[2];
    up[2]=dir[0]*side[1]-dir[1]*side[0];
    radius=fminf(fmaxf(0,radius),0.2f*dist);
    out->centre_clear=trace(listener,end,user)!=0;
    clear=out->centre_clear;
    out->rays=1;
    for(int j=0;j<16;j++)
    {
        if(j==4 && !refine && (clear==0||clear==5)) break;
        float r2=disk[j][0]*disk[j][0]+disk[j][1]*disk[j][1];
        for(int k=0;k<3;k++) {
            offset[k]=radius*(disk[j][0]*side[k]+disk[j][1]*up[k]);
            a[k]=listener[k]+offset[k];
            b[k]=end[k]+offset[k];
        }
        if(trace(a,b,user)) clear++;
        else if(out->centre_clear && r2<best) {
            best=r2;out->witness_valid=1;
            memcpy(out->witness_offset,offset,sizeof(offset));
        }
        out->rays++;
    }
    out->visibility=(float)clear/out->rays;
}

void SA_OCC_SetVisibility(sa_occ_filter_t *s, float visibility, int immediate)
{
    /* Amplitude floors inspired by the Phase 1 lab's generic wall profiles.
     * A single clear fraction controls all three bands; the transmission
     * floor is frequency-dependent and intentionally not zero. */
    static const float blocked[3] = {0.12f, 0.025f, 0.004f};
    if(!(visibility >= 0.0f)) visibility = 0.0f;
    if(visibility > 1.0f) visibility = 1.0f;
    float gain[3];
    for(int k=0; k<3; ++k)
        gain[k] = blocked[k] + visibility*(1.0f-blocked[k]);
    SA_OCC_SetGains(s, gain, immediate);
}

void SA_OCC_SetGains(sa_occ_filter_t *s, const float gain[3], int immediate)
{
    for(int k=0; k<3; ++k)
    {
        s->target[k] = fmaxf(0.0f, fminf(1.0f, gain[k]));
        if(immediate || !s->initialized)
            s->gain[k] = s->target[k];
    }
    s->initialized = 1;
}

static void apply(sa_occ_filter_t *s,float *samples,int count,float closing,float opening)
{
    /* 2 cascaded one-pole LPs at 400 and 2400 Hz, plus complementary
     * residuals. All three bands sum to the original sample at unity.
     * Coefficients: 1-exp(-2*pi*f/44100), and 1-exp(-1/(44100*tau)).
     * Legacy: 35/60 ms. Responsive: 12/18 ms, same filter/gain targets. */
    const float lf = 0.055396f, hf = 0.289608f;
    if(!s->initialized)
        SA_OCC_SetVisibility(s, 1.0f, 1);
    if(s->gain[0] == 1.0f && s->gain[1] == 1.0f && s->gain[2] == 1.0f &&
       s->target[0] == 1.0f && s->target[1] == 1.0f && s->target[2] == 1.0f)
    {
        /* Seed the filters at the last dry sample for a future transition.
         * The first blocked sample's filter contribution starts at zero. */
        if(count > 0)
            s->low1 = s->low2 = s->high1 = s->high2 = samples[count-1];
        return;
    } /* byte-identical HRTF-only path (no extra filtering) */
    for(int i=0; i<count; ++i)
    {
        float x = samples[i];
        for(int k=0; k<3; ++k)
        {
            float diff = s->target[k] - s->gain[k];
            if(fabsf(diff) < 0.0001f)
                s->gain[k] = s->target[k];
            else
                s->gain[k] += diff * (diff < 0.0f ? closing : opening);
        }
        s->low1 += lf*(x-s->low1);
        s->low2 += lf*(s->low1-s->low2);
        s->high1 += hf*(x-s->high1);
        s->high2 += hf*(s->high1-s->high2);
        samples[i] = s->gain[2]*x +
            (s->gain[1]-s->gain[2])*s->high2 +
            (s->gain[0]-s->gain[1])*s->low2;
    }
    /* Avoid denormal stalls during long silence, without audible truncation. */
    if(fabsf(s->low1) < 1e-20f) s->low1 = 0.0f;
    if(fabsf(s->low2) < 1e-20f) s->low2 = 0.0f;
    if(fabsf(s->high1) < 1e-20f) s->high1 = 0.0f;
    if(fabsf(s->high2) < 1e-20f) s->high2 = 0.0f;
}




void SA_OCC_ApplyResponse(sa_occ_filter_t *s,float *samples,int count,int fast)
{
    apply(s,samples,count,fast?0.0018878605f:0.000647668f,fast?0.0012589700f:0.000377857f);
}

void SA_OCC_ApplyComplementary(sa_occ_filter_t *s,float *samples,int count,int fast)
{
    apply(s,samples,count,fast?0.0012589700f:0.000377857f,fast?0.0018878605f:0.000647668f);
}

void SA_OCC_Apply(sa_occ_filter_t *s,float *samples,int count)
{
    SA_OCC_ApplyResponse(s,samples,count,0);
}

int SA_OCC_ProbeDue(double now,double last,int valid,int fast,
    double slow_interval,double fast_interval,double min_interval,float motion_threshold,
    const float listener[3],const float source[3],const float old_listener[3],const float old_source[3])
{
    if(!valid || now<last) return 1;
    double age=now-last;
    if(!fast) return age>=slow_interval;
    if(age>=fast_interval) return 1;
    if(age<min_interval) return 0;
    float move2=0;
    for(int k=0;k<3;k++)
    {
        float l=listener[k]-old_listener[k],s=source[k]-old_source[k];
        move2+=l*l+s*s;
    }
    return move2>=motion_threshold*motion_threshold;
}

