/* Standalone bounded room estimation and feedback delay network (FDN).
 * GPL-3.0-or-later. No game data, SDK, allocations or engine globals. */
#include "sa_room.h"
#include <math.h>
#include <string.h>

static float clampf(float x,float lo,float hi)
{
    return fminf(hi,fmaxf(lo,x));
}

int SA_ROOM_Estimate(const float listener[3],sa_room_trace_fn trace,void *user,
    sa_room_profile_t *out)
{
    const float scale=.0254f; /* approximate metres per engine unit */
    float sum=0;
    int invalid=0;
    memset(out,0,sizeof(*out));
    if(!trace) return 0;
    /* 6 axial + 12 edge + 8 diagonal directions, normalized. No listener
     * orientation enters the estimator, so head rotation is invariant. */
    for(int x=-1;x<=1;x++)
      for(int y=-1;y<=1;y++)
        for(int z=-1;z<=1;z++)
        {
            const int n=x*x+y*y+z*z;
            float end[3],f,len;
            if(!n) continue;
            len=SA_ROOM_RANGE/sqrtf((float)n);
            end[0]=listener[0]+len*x;
            end[1]=listener[1]+len*y;
            end[2]=listener[2]+len*z;
            f=trace(listener,end,user);
            out->rays++;
            if(!(f>0.0f) || f>1.0f)
            {
                invalid++;
                continue;
            }
            if(f<1.0f)
            {
                out->hits++;
                sum+=f*SA_ROOM_RANGE*scale;
            }
            if(n==1)
            {
                int axis=x?0:y?1:2;
                out->span_m[axis]+=f*SA_ROOM_RANGE*scale;
            }
        }
    /* Invalid origin (e.g. embedded in a moving brush) should not invent
     * a tiny highly reverberant room. Keep a previous valid setting. */
    if(invalid) return 0;
    out->valid=1;
    out->enclosure=(float)out->hits/SA_ROOM_RAYS;
    out->mean_m=out->hits?sum/out->hits:SA_ROOM_RANGE*scale;
    /* Average radial hit distance is a proxy, not a measured mean free
     * path. More escaping rays increase effective energy loss per bounce. */
    const float path=clampf(1.6f*out->mean_m,0.6f,24.0f);
    const float reflectance[3]={.87f,.76f,.53f};
    const float escape=.15f+.85f*out->enclosure;
    for(int k=0;k<3;k++)
        out->rt60[k]=clampf(13.8155106f*path/(343.0f*-logf(reflectance[k]*escape)),.15f,3.0f);
    /* Strongly suppress the artificial diffuse field in open space. */
    out->wet=out->enclosure*out->enclosure*(.55f+.45f*clampf(out->mean_m/8.0f,0,1));
    return 1;
}

/* Unequal fixed lengths (about 30-72 ms). They are not changed while
 * moving, so the late field cannot produce propagation-delay pitch bends. */
static const int lengths[SA_ROOM_LINES]={1307,1543,1777,2017,2239,2521,2789,3163};
static const int ap_lengths[SA_ROOM_APS]={293,487,751};
static const float inject[SA_ROOM_LINES]={1,1,-1,1,-1,-1,1,-1};
static const float listen_l[SA_ROOM_LINES]={1,1,1,-1,1,-1,-1,-1};
static const float listen_r[SA_ROOM_LINES]={1,-1,1,1,-1,1,-1,-1};
static const float norm=.3535533905932738f;

void SA_ROOM_Reset(sa_room_t *r)
{
    memset(r,0,sizeof(*r));
}

void SA_ROOM_SetProfile(sa_room_t *r,const sa_room_profile_t *p,float mix_db,float decay_scale)
{
    float g2=0;
    const float scale=clampf(decay_scale,.5f,2.0f);
    for(int i=0;i<SA_ROOM_LINES;i++)
    {
        for(int k=0;k<3;k++)
        {
            const float rt=clampf(p->rt60[k]*scale,.15f,5.0f);
            r->target_gain[i][k]=expf(-6.907755279f*lengths[i]/(SA_ROOM_RATE*rt));
            if(!r->initialized) r->gain[i][k]=r->target_gain[i][k];
        }
        g2+=r->target_gain[i][1]*r->target_gain[i][1];
    }
    /* Approximate steady-state decorrelated white-noise normalization.
     * Keeps long tails from becoming much louder simply due to decay. */
    const float normalize=sqrtf(fmaxf(.05f,SA_ROOM_LINES-g2));
    r->target_wet=p->valid?clampf(p->wet,0,1)*powf(10,clampf(mix_db,-30,0)/20)*normalize:0;
    if(!r->initialized) r->wet=0; /* smooth first activation */
    r->initialized=1;
}

static float clean(float x)
{
    /* Reject NaN/Inf and suppress denormals without affecting useful audio. */
    return fabsf(x)>=1e-20f && fabsf(x)<1e6f?x:0;
}

void SA_ROOM_Apply(sa_room_t *r,const float *input,float *left,float *right,int count)
{
    /* 1-exp(-1/(44100*.30)), and first-order LP at 400/2400 Hz.
     * Band gains are monotone, making the feedback filter a convex sum
     * of stable lowpass responses, bounded by the low-band gain. */
    const float slew=.00007558293f, low=.055396f, high=.289608f;
    if(!r->initialized)
    {
        memset(left,0,count*sizeof(*left));
        memset(right,0,count*sizeof(*right));
        return;
    }
    for(int n=0;n<count;n++)
    {
        float x=input?clampf(clean(input[n]),-4,4):0;
        float f[SA_ROOM_LINES],sum=0,l=0,rr=0;
        /* Three short, fixed allpasses spread the initial returns. */
        for(int j=0;j<SA_ROOM_APS;j++)
        {
            int p=r->ap_pos[j];
            const float old=r->ap[j][p],y=old-.5f*x;
            r->ap[j][p]=clean(x+.5f*y);
            if(++p==ap_lengths[j]) p=0;
            r->ap_pos[j]=p;x=y;
        }
        for(int j=0;j<SA_ROOM_LINES;j++)
        {
            const float y=r->line[j][r->pos[j]];
            r->lp_lo[j]=clean(r->lp_lo[j]+low*(y-r->lp_lo[j]));
            r->lp_hi[j]=clean(r->lp_hi[j]+high*(y-r->lp_hi[j]));
            for(int k=0;k<3;k++)
                r->gain[j][k]+=slew*(r->target_gain[j][k]-r->gain[j][k]);
            const float *g=r->gain[j];
            f[j]=g[2]*y+(g[1]-g[2])*r->lp_hi[j]+(g[0]-g[1])*r->lp_lo[j];
            sum+=f[j];
            l+=listen_l[j]*y;rr+=listen_r[j]*y;
        }
        /* Orthogonal Householder feedback: energy-preserving mixing,
         * with each line's strictly sub-unity damping applied first. */
        for(int j=0;j<SA_ROOM_LINES;j++)
        {
            int p=r->pos[j];
            r->line[j][p]=clean(.25f*sum-f[j]+norm*inject[j]*x);
            if(++p==lengths[j]) p=0;
            r->pos[j]=p;
        }
        r->wet+=slew*(r->target_wet-r->wet);
        left[n]=clean(norm*r->wet*l);
        right[n]=clean(norm*r->wet*rr);
    }
}

/* No UI/speech/stream/ambient fallback send. AUTO is ambiguous, so
 * require a distance-attenuated event rather than a global announcement. */
int SA_ROOM_LocalEligible(int listener_owned,int reserved_ambient,int explicit_local,
    int sentence,int isolated,sa_room_event_t event,int attenuated)
{
    if(!listener_owned || reserved_ambient || explicit_local || sentence || isolated)
        return 0;
    switch(event)
    {
        case SA_ROOM_EVENT_WEAPON:
        case SA_ROOM_EVENT_BODY:
        case SA_ROOM_EVENT_ITEM:
            return 1;
        case SA_ROOM_EVENT_AUTO:
            return attenuated!=0;
        default:
            return 0;
    }
}

float SA_ROOM_LocalWeight(float db)
{
    return powf(10.0f,clampf(db,-30.0f,0.0f)/20.0f);
}

float SA_ROOM_LocalSample(int left,int right,float weight)
{
    /* Stereo average in float, not an integer sum; keep the original
     * panned dry samples untouched and avoid signed overflow. */
    return ((float)left+(float)right)*(weight/65536.0f);
}
