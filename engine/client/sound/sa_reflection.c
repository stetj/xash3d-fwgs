/* Original first-order acoustic reflection search and delay taps. GPL-3.0-or-later. */
#include "sa_reflection.h"
#include <math.h>
#include <string.h>

typedef struct { sa_ref_trace_fn fn; void *user; int used,max; } search_t;
static float dot(const float a[3],const float b[3]) { return a[0]*b[0]+a[1]*b[1]+a[2]*b[2]; }
static void sub(const float a[3],const float b[3],float v[3]) { for(int k=0;k<3;k++) v[k]=a[k]-b[k]; }
static float norm(float v[3])
{
    float n=sqrtf(dot(v,v));
    if(n>0.001f) for(int k=0;k<3;k++) v[k]/=n;
    return n;
}
static float clamp(float x,float lo,float hi) { return fmaxf(lo,fminf(x,hi)); }
static int query(search_t *s,const float a[3],const float b[3],sa_ref_hit_t *h)
{
    if(s->used>=s->max) return 0;
    s->used++;
    if(!s->fn(a,b,h,s->user)) return 0;
    float n=norm(h->normal);
    return n>0.9f && n<1.1f && isfinite(dot(h->point,h->point));
}
int SA_REF_SamePlane(const sa_ref_path_t *a,const sa_ref_path_t *b)
{
    return a->entity==b->entity && dot(a->normal,b->normal)>0.998f && fabsf(a->plane-b->plane)<1.25f;
}
static int matches(search_t *s,const float from[3],const float point[3],const sa_ref_path_t *p)
{
    float dir[3],end[3],delta[3];
    sa_ref_hit_t h;
    sub(point,from,dir);
    if(norm(dir)<2 || dot(dir,p->normal)>-0.02f) return 0;
    /* Extend along the actual leg, beyond the predicted mathematical surface.
     * Check the first intersection, not just clear-to-point rays, so an
     * opening in a coplanar wall cannot supply an invented reflection. */
    for(int k=0;k<3;k++) end[k]=point[k]+dir[k]*3.0f;
    if(!query(s,from,end,&h)) return 0;
    if(h.entity!=p->entity || dot(h.normal,p->normal)<0.998f ||
       fabsf(dot(h.point,p->normal)-p->plane)>1.25f) return 0;
    sub(h.point,point,delta);
    return dot(delta,delta)<9.0f;
}
static int evaluate(search_t *s,const float l[3],const float src[3],float direct,sa_ref_path_t *p)
{
    float dl=dot(l,p->normal)-p->plane, ds=dot(src,p->normal)-p->plane;
    float image[3],v[3],a[3],b[3],u[3],w[3];
    if(s->max-s->used<6 || dl<1 || ds<1 || direct<0.01f) return 0;
    float t=dl/(dl+ds);
    for(int k=0;k<3;k++) {
        image[k]=src[k]-2.0f*ds*p->normal[k];
        p->point[k]=l[k]+t*(image[k]-l[k]);
    }
    sub(p->point,l,a);sub(p->point,src,b);
    float la=norm(a),lb=norm(b);
    p->length=la+lb;
    p->excess=fmaxf(0,p->length-direct);
    /* Relative arrival delay, nominal 1 inch per engine unit at 343 m/s.
     * No absolute propagation delay is imposed on the direct path. */
    p->delay_samples=p->excess*(0.0254f*44100.0f/343.0f);
    if(la<2 || lb<2 || p->delay_samples>SA_REF_MAX_DELAY || p->length>1024 ||
       !isfinite(p->length)) return 0;
    if(!matches(s,l,p->point,p)||!matches(s,src,p->point,p)) return 0;
    /* Require a finite patch around the specular point; partial coverage at
     * edges reduces gain. Four tangential probes, world-geometry verified. */
    if(fabsf(p->normal[2])<0.95f) { u[0]=-p->normal[1];u[1]=p->normal[0];u[2]=0; }
    else { u[0]=0;u[1]=-p->normal[2];u[2]=p->normal[1]; }
    norm(u);
    w[0]=p->normal[1]*u[2]-p->normal[2]*u[1];
    w[1]=p->normal[2]*u[0]-p->normal[0]*u[2];
    w[2]=p->normal[0]*u[1]-p->normal[1]*u[0];
    int covered=0;
    for(int j=0;j<4;j++)
    {
        const float *axis=j<2?u:w;
        for(int k=0;k<3;k++) v[k]=p->point[k]+((j&1)?-4.0f:4.0f)*axis[k];
        covered+=matches(s,l,v,p);
    }
    if(covered<2) return 0;
    p->coverage=covered*0.25f;
    /* Generic broad-band hard-surface response, NOT material data.
     * Path spread relative to the existing dry distance attenuation. */
    float spread=clamp(direct/p->length,0,1)*p->coverage;
    p->gain[0]=0.82f*spread;
    p->gain[1]=0.63f*spread;
    p->gain[2]=0.43f*spread;
    return 1;
}
static void offer(sa_ref_result_t *r,float scores[SA_REF_MAX_PATHS],const sa_ref_path_t *p,float score)
{
    int k=0;
    for(;k<r->count;k++)
    {
        if(SA_REF_SamePlane(&r->paths[k],p)) return;
        if(score>scores[k]) break;
    }
    if(k>=SA_REF_MAX_PATHS) return;
    if(r->count<SA_REF_MAX_PATHS) r->count++;
    for(int j=r->count-1;j>k;j--) { r->paths[j]=r->paths[j-1];scores[j]=scores[j-1]; }
    r->paths[k]=*p;scores[k]=score;
}
void SA_REF_Find(const float listener[3],const float source[3],
    const sa_ref_result_t *previous,sa_ref_trace_fn trace,void *user,int max_rays,sa_ref_result_t *out)
{
    static const float dirs[][3]={
        {1,0,0},{-1,0,0},{0,1,0},{0,-1,0},{0,0,1},{0,0,-1},
        {.707107f,.707107f,0},{-.707107f,.707107f,0},{.707107f,-.707107f,0},{-.707107f,-.707107f,0},
        {.577350f,.577350f,.577350f},{-.577350f,.577350f,.577350f},
        {.577350f,-.577350f,.577350f},{-.577350f,-.577350f,.577350f},
        {.577350f,.577350f,-.577350f},{-.577350f,.577350f,-.577350f},
        {.577350f,-.577350f,-.577350f},{-.577350f,-.577350f,-.577350f}};
    sa_ref_result_t old={0},r={0};
    sa_ref_path_t examined[40];
    int examined_count=0;
    float scores[SA_REF_MAX_PATHS]={0},d[3],end[3];
    search_t s={trace,user,0,max_rays>SA_REF_MAX_RAYS?SA_REF_MAX_RAYS:max_rays};
    if(previous) old=*previous;
    memset(out,0,sizeof(*out));
    if(!trace || s.max<7) return;
    sub(source,listener,d);
    float direct=norm(d);
    if(!isfinite(direct)||direct<0.01f||direct>1024) return;
    /* Revalidate old planes first. Hysteresis resists rank swapping. */
    for(int k=0;k<old.count && k<SA_REF_MAX_PATHS;k++)
    {
        sa_ref_path_t p=old.paths[k];
        if(evaluate(&s,listener,source,direct,&p))
        { offer(&r,scores,&p,p.gain[0]*1.16f);examined[examined_count++]=p; }
    }
    /* World-aligned rays, independent of head rotation. Alternate the
     * listener and source origins so both can contribute plane candidates. */
    for(int j=0;j<(int)(sizeof(dirs)/sizeof(dirs[0])) && s.used+7<=s.max;j++)
      for(int side=0;side<2 && s.used+7<=s.max;side++)
      {
        const float *o=side?source:listener;
        sa_ref_hit_t h;
        for(int k=0;k<3;k++) end[k]=o[k]+384.0f*dirs[j][k];
        if(!query(&s,o,end,&h)) continue;
        sa_ref_path_t p={0};
        memcpy(p.normal,h.normal,sizeof(p.normal));
        p.plane=dot(h.point,h.normal);p.entity=h.entity;
        int duplicate=0;
        for(int k=0;k<examined_count;k++) if(SA_REF_SamePlane(&examined[k],&p)) {duplicate=1;break;}
        if(duplicate) continue;
        if(examined_count<40) examined[examined_count++]=p;
        if(evaluate(&s,listener,source,direct,&p)) offer(&r,scores,&p,p.gain[0]);
      }
    r.rays=s.used;
    *out=r;
}

void SA_REF_ResetHistory(sa_ref_history_t *h) { h->write=h->available=0; }
void SA_REF_Push(sa_ref_history_t *h,const float *input,int count)
{
    for(int i=0;i<count;i++) {
        h->data[h->write]=input?input[i]:0;
        h->write=(h->write+1)&(SA_REF_HISTORY_SIZE-1);
        if(h->available<SA_REF_HISTORY_SIZE) h->available++;
    }
}
void SA_REF_SetDelay(sa_ref_delay_t *d,float samples,int immediate)
{
    samples=clamp(samples,0,SA_REF_MAX_DELAY);
    d->requested=samples;
    if(immediate||!d->initialized) {
        d->from=d->to=samples;d->progress=SA_REF_DELAY_FADE;d->initialized=1;
    }
}
static float past(const sa_ref_history_t *h,int ago)
{
    if(ago<0||(unsigned)ago>=h->available) return 0;
    return h->data[(h->write-1-(unsigned)ago)&(SA_REF_HISTORY_SIZE-1)];
}
static float tap(const sa_ref_history_t *h,int ago,float delay)
{
    int whole=(int)delay;
    float frac=delay-whole;
    float a=past(h,ago+whole),b=past(h,ago+whole+1);
    return a+(b-a)*frac;
}
void SA_REF_Read(const sa_ref_history_t *h,sa_ref_delay_t *d,float *out,int count)
{
    if(!d->initialized) { memset(out,0,(size_t)count*sizeof(*out));return; }
    for(int i=0;i<count;i++)
    {
        if(d->progress>=SA_REF_DELAY_FADE && fabsf(d->requested-d->to)>=1.0f)
        { d->from=d->to;d->to=d->requested;d->progress=0; }
        int ago=count-1-i;
        if(d->progress>=SA_REF_DELAY_FADE) out[i]=tap(h,ago,d->to);
        else
        {
            /* Two FIXED fractional taps, smooth crossfade. No moving read
             * pointer, no delay jumps, no accumulated pitch error.
             * Queue the latest requested target until this fade finishes. */
            float t=(float)d->progress/(SA_REF_DELAY_FADE-1);
            t=t*t*(3.0f-2.0f*t);
            float a=tap(h,ago,d->from),b=tap(h,ago,d->to);
            out[i]=a+(b-a)*t;
            d->progress++;
        }
    }
}
