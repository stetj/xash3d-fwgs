/* Original synthetic finite-plane geometry and delayed-arrival tests. */
#include "sa_reflection.h"
#include <math.h>
#include <stdio.h>
#include <string.h>
#define CHECK(x) do { if(!(x)) { fprintf(stderr,"FAIL %d: %s\n",__LINE__,#x);return 1; } } while(0)
typedef struct { int mode,calls; } scene_t;
static int trace(const float a[3],const float b[3],sa_ref_hit_t *h,void *user)
{
    scene_t *s=user;s->calls++;
    float best=1.0f;int ax=-1;float sign=0;
    if(s->mode==0) return 0;
    /* Mode 1: a single plane y=0, facing +y. Mode 2: gap at specular
     * midpoint; mode 3: tiny isolated patch; mode 4: six-sided room. */
    if(s->mode<4)
    {
        if(a[1]<=0 || b[1]>=0) return 0;
        best=a[1]/(a[1]-b[1]);
        float x=a[0]+best*(b[0]-a[0]),z=a[2]+best*(b[2]-a[2]);
        if(s->mode==2 && fabsf(x)<5 && fabsf(z-48)<5) return 0;
        if(s->mode==3 && (fabsf(x)>1||fabsf(z-48)>1)) return 0;
        ax=1;sign=1;
    }
    else
    {
        const float lo[3]={-128,-96,0},hi[3]={128,96,128};
        for(int k=0;k<3;k++)
        {
            if(a[k]<lo[k]||a[k]>hi[k]) return 0;
            if(b[k]<lo[k] || b[k]>hi[k])
            {
                float face=b[k]<lo[k]?lo[k]:hi[k];
                float t=(face-a[k])/(b[k]-a[k]);
                if(t<best) {best=t;ax=k;sign=b[k]<lo[k]?1:-1;}
            }
        }
    }
    if(ax<0) return 0;
    memset(h,0,sizeof(*h));
    for(int k=0;k<3;k++) h->point[k]=a[k]+best*(b[k]-a[k]);
    h->normal[ax]=sign;
    h->entity=0;
    return 1;
}
static sa_ref_history_t history;
int main(void)
{
    const float l[3]={-30,32,48},src[3]={30,32,48},moved[3]={-20,32,48};
    scene_t sc={1,0};
    sa_ref_result_t a={0},b={0},c={0};
    SA_REF_Find(l,src,NULL,trace,&sc,SA_REF_MAX_RAYS,&a);
    CHECK(a.count==1 && a.rays==sc.calls && a.rays<=SA_REF_MAX_RAYS);
    float length=sqrtf(60*60+64*64);
    CHECK(fabsf(a.paths[0].point[0])<0.01f && fabsf(a.paths[0].point[1])<0.01f);
    CHECK(fabsf(a.paths[0].length-length)<0.01f);
    CHECK(fabsf(a.paths[0].delay_samples-(length-60)*0.0254f*44100/343)<0.02f);
    CHECK(a.paths[0].coverage==1 && a.paths[0].gain[0]>a.paths[0].gain[1] && a.paths[0].gain[1]>a.paths[0].gain[2]);
    printf("Analytic plane: length %.3f, extra %.3f, delay %.3f ms, patch %.0f%%\n",a.paths[0].length,a.paths[0].excess,a.paths[0].delay_samples/44.1f,a.paths[0].coverage*100);
    SA_REF_Find(moved,src,&a,trace,&sc,SA_REF_MAX_RAYS,&b);
    CHECK(b.count==1 && SA_REF_SamePlane(&a.paths[0],&b.paths[0]));
    CHECK(fabsf(b.paths[0].point[0]-5)<0.02f);
    SA_REF_Find(src,l,&a,trace,&sc,SA_REF_MAX_RAYS,&b);
    CHECK(b.count==1 && fabsf(b.paths[0].length-a.paths[0].length)<0.01f);
    sc.mode=2;
    SA_REF_Find(l,src,&a,trace,&sc,SA_REF_MAX_RAYS,&b);
    CHECK(b.count==0);
    sc.mode=3;
    SA_REF_Find(l,src,&a,trace,&sc,SA_REF_MAX_RAYS,&b);
    CHECK(b.count==0);
    sc.mode=4;sc.calls=0;
    SA_REF_Find(l,src,NULL,trace,&sc,SA_REF_MAX_RAYS,&c);
    CHECK(c.count==3 && c.rays==sc.calls && c.rays<=SA_REF_MAX_RAYS);
    for(int i=0;i<c.count;i++)
      for(int j=i+1;j<c.count;j++) CHECK(!SA_REF_SamePlane(&c.paths[i],&c.paths[j]));
    printf("Room: %d distinct reflected arrivals, %d traces\n",c.count,c.rays);
    sc.mode=0;sc.calls=0;
    SA_REF_Find(l,src,&c,trace,&sc,10,&b);
    CHECK(b.count==0 && sc.calls<=10);
    /* Two fractional taps with independent states, same history. */
    float in[256]={0},out[256],other[256];
    sa_ref_delay_t da={0},db={0};
    SA_REF_ResetHistory(&history);
    SA_REF_SetDelay(&da,10.5f,1);SA_REF_SetDelay(&db,80,1);
    in[0]=1;SA_REF_Push(&history,in,256);
    SA_REF_Read(&history,&da,out,256);SA_REF_Read(&history,&db,other,256);
    for(int i=0;i<256;i++) {
        CHECK(fabsf(out[i]-((i==10||i==11)?0.5f:0))<1e-6f);
        CHECK(other[i]==(i==80?1.0f:0));
    }
    SA_REF_ResetHistory(&history);SA_REF_SetDelay(&da,511,1);
    SA_REF_Push(&history,in,256);SA_REF_Read(&history,&da,out,256);
    for(int i=0;i<256;i++) CHECK(out[i]==0);
    SA_REF_Push(&history,NULL,256);SA_REF_Read(&history,&da,out,256);
    CHECK(out[255]==1);
    /* Explicit logical reset prevents previous voice data leaking. */
    SA_REF_ResetHistory(&history);SA_REF_Push(&history,NULL,256);
    SA_REF_Read(&history,&da,out,256);
    for(int i=0;i<256;i++) CHECK(out[i]==0);
    /* Fill and wrap history, including the maximum supported lag. Input
     * remains constant while updates arrive faster than the crossfade. */
    for(int i=0;i<256;i++) in[i]=0.25f;
    for(int j=0;j<40;j++) SA_REF_Push(&history,in,256);
    SA_REF_SetDelay(&da,SA_REF_MAX_DELAY,1);
    for(int j=0;j<80;j++)
    {
        SA_REF_SetDelay(&da,(float)(30+(j*113)%4000),0);
        SA_REF_Push(&history,in,256);
        SA_REF_Read(&history,&da,out,256);
        for(int i=0;i<256;i++) CHECK(out[i]==0.25f);
    }
    SA_REF_SetDelay(&da,75.25f,0);
    for(int j=0;j<14;j++) {SA_REF_Push(&history,in,256);SA_REF_Read(&history,&da,out,256);}
    CHECK(fabsf(da.to-75.25f)<0.01f && da.progress>=SA_REF_DELAY_FADE);
    puts("PASS: verified finite specular paths, patch rejection, stable identity, bounded search, fractional delays, independent taps, tail and crossfade");
    return 0;
}
