/* Original bounded acoustic path search. GPL-3.0-or-later. */
#include "sa_diffraction.h"
#include <math.h>
#include <string.h>

typedef struct {
    sa_dif_trace_fn trace;
    void *user;
    int used, max;
    float direct;
    const float *listener, *source;
} search_t;

static float clamp(float x,float lo,float hi) { return fmaxf(lo,fminf(hi,x)); }
static float dot(const float a[3],const float b[3]) { return a[0]*b[0]+a[1]*b[1]+a[2]*b[2]; }
static void sub(const float a[3],const float b[3],float out[3]) { for(int k=0;k<3;k++) out[k]=a[k]-b[k]; }
static float norm(float v[3])
{
    float n=sqrtf(dot(v,v));
    if(n>0.001f) for(int k=0;k<3;k++) v[k]/=n;
    return n;
}
static float query(search_t *s,const float a[3],const float b[3])
{
    if(s->used>=s->max) return 0;
    s->used++;
    float f=s->trace(a,b,s->user);
    return isfinite(f)?clamp(f,0,1):0;
}
static int check(search_t *s,int bends,const float p[2][3],sa_dif_path_t *out)
{
    float d[3],prev[3]={0}, length=0, angle=0;
    const float *a=s->listener;
    if(bends<1||bends>2||s->max-s->used<bends+1) return 0;
    for(int j=0;j<=bends;j++)
    {
        const float *b=j==bends?s->source:p[j];
        sub(b,a,d);
        float len=norm(d);
        if(len<0.5f || !isfinite(len)) return 0;
        length+=len;
        if(j>0) angle+=acosf(clamp(dot(d,prev),-1,1));
        memcpy(prev,d,sizeof(prev));
        a=b;
    }
    float excess=fmaxf(0,length-s->direct);
    if(excess>192.0f || length>s->direct*4.0f+32.0f) return 0;
    a=s->listener;
    for(int j=0;j<=bends;j++)
    {
        const float *b=j==bends?s->source:p[j];
        if(query(s,a,b)<1.0f) return 0;
        a=b;
    }
    memset(out,0,sizeof(*out));
    out->bends=bends;
    memcpy(out->points,p,bends*3*sizeof(float));
    out->length=length;
    out->excess=excess;
    out->angle=angle;
    /* Largest at grazing angles, with lower frequencies bending best.
     * Max low-band gain 0.78, so the wall contribution + this path <= unity.
     * Existing distance falloff already applied to the input; ratio accounts
     * for the additional travelled distance without double-counting. */
    float low=0.78f*clamp(s->direct/length,0,1)/(1.0f+excess/160.0f+0.20f*angle);
    out->gain[0]=low;
    out->gain[1]=low/(1.0f+1.25f*angle+excess/65.0f);
    out->gain[2]=low/(1.0f+4.0f*angle+excess/24.0f);
    return 1;
}

static int candidate(search_t *s,const float anchor[3],const float near[3],
    const float far[3],const float axis[3],float radius,sa_dif_path_t *best)
{
    float p[2][3]={{0}};
    sa_dif_path_t tmp;
    int found=0;
    for(int k=0;k<3;k++) p[0][k]=anchor[k]+radius*axis[k];
    if(check(s,1,p,&tmp)) { *best=tmp; found=1; }
    /* Two-sided wall edges: a dogleg can clear a thick doorway when a
     * single midpoint ray would intersect its reveal. */
    for(int k=0;k<3;k++) {
        p[0][k]=near[k]+radius*axis[k];
        p[1][k]=far[k]+radius*axis[k];
    }
    if(check(s,2,p,&tmp) && (!found||tmp.length<best->length)) { *best=tmp; found=1; }
    return found;
}

int SA_DIF_FindEdge(const float listener[3],const float source[3],const float *edge_offset,
    const sa_dif_path_t *previous,sa_dif_trace_fn trace,void *user,
    int max_rays,sa_dif_path_t *result)
{
    static const float radii[]={8,20,40,72,112,168};
    static const float xy[][2]={{1,0},{-1,0},{0,1},{0,-1},{0.70710678f,0.70710678f},{-0.70710678f,0.70710678f},{0.70710678f,-0.70710678f},{-0.70710678f,-0.70710678f}};
    float dir[3],side[3],up[3],anchor[3],near[3],far[3];
    sa_dif_path_t best={0},tmp,ringbest,old={0};
    search_t s={trace,user,0,max_rays,0,listener,source};
    if(previous) old=*previous; /* safe to reuse result as previous */
    memset(result,0,sizeof(*result));
    if(!trace || max_rays<5) return 0;
    if(s.max>SA_DIF_MAX_RAYS) s.max=SA_DIF_MAX_RAYS;
    sub(source,listener,dir);
    s.direct=norm(dir);
    if(!(s.direct>2) || !isfinite(s.direct)) return 0;
    float seed_l[3],seed_s[3];
    memcpy(seed_l,listener,sizeof(seed_l));memcpy(seed_s,source,sizeof(seed_s));
    float f=query(&s,listener,source);
    if(f>=1.0f && edge_offset)
    {
        /* The edge witness was measured separately; confirm it before
         * using the hit to locate a candidate waypoint. */
        for(int k=0;k<3;k++) {seed_l[k]+=edge_offset[k];seed_s[k]+=edge_offset[k];}
        f=query(&s,seed_l,seed_s);
    }
    if(f>=1.0f) { result->rays=s.used; return 0; }
    float b=query(&s,seed_s,seed_l);
    if(f<=0 || b<=0) { result->rays=s.used; return 0; }
    if(old.bends && check(&s,old.bends,old.points,&tmp)) best=tmp;
    float t0=f*s.direct, t1=(1-b)*s.direct;
    if(t0>t1) { float swap=t0;t0=t1;t1=swap; }
    for(int k=0;k<3;k++) {
        anchor[k]=seed_l[k]+dir[k]*(t0+t1)*0.5f;
        near[k]=seed_l[k]+dir[k]*fmaxf(1,t0-3);
        far[k]=seed_l[k]+dir[k]*fminf(s.direct-1,t1+3);
    }
    if(fabsf(dir[2])<0.95f) { side[0]=-dir[1];side[1]=dir[0];side[2]=0; }
    else { side[0]=0;side[1]=-dir[2];side[2]=dir[1]; }
    norm(side);
    up[0]=dir[1]*side[2]-dir[2]*side[1];
    up[1]=dir[2]*side[0]-dir[0]*side[2];
    up[2]=dir[0]*side[1]-dir[1]*side[0];
    float previous_radius=0;
    for(int r=0;r<(int)(sizeof(radii)/sizeof(radii[0])) && s.used+5<=s.max;r++)
    {
        int winning=-1;
        memset(&ringbest,0,sizeof(ringbest));
        for(int j=0;j<8 && s.used+5<=s.max;j++)
        {
            float axis[3];
            for(int k=0;k<3;k++) axis[k]=xy[j][0]*side[k]+xy[j][1]*up[k];
            if(candidate(&s,anchor,near,far,axis,radii[r],&tmp) &&
                (!ringbest.bends || tmp.length<ringbest.length)) { ringbest=tmp;winning=j; }
        }
        if(winning>=0)
        {
            float axis[3],lo=previous_radius,hi=radii[r];
            for(int k=0;k<3;k++) axis[k]=xy[winning][0]*side[k]+xy[winning][1]*up[k];
            /* Refine towards the edge. Keep every accepted point trace-verified. */
            for(int n=0;n<3 && s.used+5<=s.max;n++)
            {
                float mid=(lo+hi)*0.5f;
                if(candidate(&s,anchor,near,far,axis,mid,&tmp))
                { hi=mid; if(tmp.length<ringbest.length) ringbest=tmp; }
                else lo=mid;
            }
            /* Hysteresis prevents flipping between near-identical routes. */
            if(!best.bends || ringbest.length+3.0f<best.length) best=ringbest;
            break;
        }
        previous_radius=radii[r];
    }
    *result=best;
    result->rays=s.used;
    return best.bends!=0;
}



int SA_DIF_Find(const float listener[3],const float source[3],
    const sa_dif_path_t *previous,sa_dif_trace_fn trace,void *user,int max_rays,sa_dif_path_t *result)
{
    return SA_DIF_FindEdge(listener,source,NULL,previous,trace,user,max_rays,result);
}
