/* Synthetic geometry and DSP tests. No game content or assets. */
#include "sa_diffraction.h"
#include "sa_occlusion.h"
#include <math.h>
#include <stdio.h>
#include <string.h>
#define CHECK(x) do { if(!(x)) { fprintf(stderr,"FAIL %d: %s\n",__LINE__,#x); return 1; } } while(0)
typedef struct { int mode, calls; float halfwidth; } scene_t;
static float box(const float a[3],const float b[3],const float lo[3],const float hi[3])
{
    float t0=0,t1=1;
    for(int k=0;k<3;k++)
    {
        float d=b[k]-a[k];
        if(fabsf(d)<1e-7f) { if(a[k]<lo[k]||a[k]>hi[k]) return 1; continue; }
        float u=(lo[k]-a[k])/d,v=(hi[k]-a[k])/d;
        if(u>v) { float swap=u;u=v;v=swap; }
        t0=fmaxf(t0,u); t1=fminf(t1,v);
        if(t0>t1) return 1;
    }
    return t0;
}
static float trace(const float a[3],const float b[3],void *user)
{
    scene_t *s=user;
    s->calls++;
    if(s->mode==0) return 1;
    float lo[3]={-s->halfwidth,-10000,-10000},hi[3]={s->halfwidth,10000,10000};
    if(s->mode==1) return box(a,b,lo,hi);
    /* Thick wall with an open doorway extending vertically. */
    hi[1]=-12;
    float f=box(a,b,lo,hi);
    lo[1]=12;hi[1]=10000;
    return fminf(f,box(a,b,lo,hi));
}
static int validate(const float a[3],const float b[3],const sa_dif_path_t *p,scene_t *s)
{
    const float *start=a;
    for(int j=0;j<=p->bends;j++) {
        const float *end=j==p->bends?b:p->points[j];
        if(trace(start,end,s)<1) return 0;
        start=end;
    }
    return p->bends>0;
}
int main(void)
{
    const float a[3]={-50,24,0},b[3]={50,24,0},far_a[3]={-50,50,0},far_b[3]={50,50,0};
    const float open_a[3]={-50,0,0},open_b[3]={50,0,0};
    sa_dif_path_t p={0},q={0}; scene_t s={0,0,8};
    CHECK(!SA_DIF_Find(a,b,NULL,trace,&s,128,&p)&&p.rays==1);
    s.mode=1;s.calls=0;
    CHECK(!SA_DIF_Find(a,b,NULL,trace,&s,128,&p));
    CHECK(s.calls==p.rays && s.calls<=128);
    s.mode=2;s.calls=0;
    CHECK(!SA_DIF_Find(open_a,open_b,NULL,trace,&s,128,&p));
    CHECK(SA_DIF_Find(a,b,NULL,trace,&s,128,&p));
    CHECK(p.rays<=128 && validate(a,b,&p,&s));
    CHECK(p.length>100 && p.excess>0 && p.gain[0]>p.gain[1] && p.gain[1]>p.gain[2]);
    CHECK(p.gain[0]<=0.78f && p.gain[2]>0);
    CHECK(p.points[0][1]<24);
    printf("Doorway path: %d bends, length %.2f, extra %.2f, gain %.3f/%.3f/%.3f, %d rays\n",
        p.bends,p.length,p.excess,p.gain[0],p.gain[1],p.gain[2],p.rays);
    CHECK(SA_DIF_Find(b,a,NULL,trace,&s,128,&q));
    CHECK(fabsf(q.length-p.length)<2.0f);
    CHECK(SA_DIF_Find(far_a,far_b,NULL,trace,&s,128,&q));
    CHECK(q.excess>p.excess && q.gain[0]<p.gain[0] && validate(far_a,far_b,&q,&s));
    printf("Deeper shadow: extra %.2f, gain %.3f/%.3f/%.3f\n",q.excess,q.gain[0],q.gain[1],q.gain[2]);
    CHECK(SA_DIF_Find(a,b,&p,trace,&s,128,&p)); /* in-place cache */
    CHECK(validate(a,b,&p,&s));
    s.mode=1;s.calls=0;
    CHECK(!SA_DIF_Find(a,b,&p,trace,&s,128,&q)&&q.bends==0);
    CHECK(s.calls==q.rays && s.calls<=128);
    s.mode=2;s.calls=0;
    SA_DIF_Find(a,b,NULL,trace,&s,5,&q);
    CHECK(s.calls<=5);
    /* Centre still clear, but a peripheral visibility ray hits the
     * doorway frame. Pre-seed only from a confirmed blocked witness. */
    const float edge_a[3]={-50,9,0},edge_b[3]={50,9,0},witness[3]={0,6,0};
    s.mode=2;s.calls=0;
    CHECK(!SA_DIF_Find(edge_a,edge_b,NULL,trace,&s,128,&q));
    s.calls=0;
    CHECK(SA_DIF_FindEdge(edge_a,edge_b,witness,NULL,trace,&s,128,&q));
    CHECK(s.calls==q.rays && q.rays<=128 && validate(edge_a,edge_b,&q,&s));
    printf("Prevalidated clear-centre edge path: %d bends, %.2f added length, %d rays\n",q.bends,q.excess,q.rays);
    s.mode=0;s.calls=0;
    CHECK(!SA_DIF_FindEdge(edge_a,edge_b,witness,&q,trace,&s,128,&q));
    CHECK(s.calls==q.rays && q.rays<=128);
    s.mode=1;s.calls=0;
    CHECK(!SA_DIF_FindEdge(edge_a,edge_b,witness,NULL,trace,&s,128,&q));
    CHECK(s.calls==q.rays && q.rays<=128);
    /* Independent secondary filter starts at silence, slews on and off.
     * Verify bounded sample steps and exact zero after decay. */
    sa_occ_filter_t f={0},direct={0};
    const float zero[3]={0,0,0};
    float x[256],d[256],prev=0,maxjump=0;
    SA_OCC_SetGains(&f,zero,1);
    SA_OCC_SetGains(&f,p.gain,0);
    for(int j=0;j<260;j++) {
        if(j==80) SA_OCC_SetGains(&f,zero,0);
        for(int n=0;n<256;n++) x[n]=d[n]=0.25f;
        SA_OCC_Apply(&f,x,256);
        SA_OCC_Apply(&direct,d,256);
        for(int n=0;n<256;n++) {
            CHECK(isfinite(x[n]) && x[n]>=0 && x[n]<=0.25f);
            CHECK(d[n]==0.25f);
            maxjump=fmaxf(maxjump,fabsf(x[n]-prev)); prev=x[n];
        }
    }
    CHECK(maxjump<0.001f && prev==0);
    printf("Secondary gain transition: max sample jump %.8f\n",maxjump);
    puts("PASS: bounded validated paths, open/closed doorway, reciprocity, cache invalidation, spectral gain and smoothing");
    return 0;
}

