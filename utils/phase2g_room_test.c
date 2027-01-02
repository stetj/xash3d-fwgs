/* Synthetic geometry and impulse/decay tests; no game data or SDK. */
#include "sa_room.h"
#include <math.h>
#include <stdio.h>
#include <string.h>
#define CHECK(x) do {if(!(x)){fprintf(stderr,"FAIL line %d: %s\n",__LINE__,#x);return 1;}}while(0)
#define PI 3.14159265358979323846
typedef struct { float half[3]; int mode,calls; } scene_t;
static float trace(const float a[3],const float b[3],void *user)
{
    scene_t *s=user;
    s->calls++;
    if(s->mode==1) return 1;
    if(s->mode==3) return 0;
    if(s->mode==2) return b[2]<a[2]?fminf(1,(-s->half[2]-a[2])/(b[2]-a[2])):1;
    float f=1;
    for(int k=0;k<3;k++)
    {
        float d=b[k]-a[k];
        if(d!=0) f=fminf(f,((d>0?s->half[k]:-s->half[k])-a[k])/d);
    }
    return f;
}

static sa_room_t room,other;
static float in[256],l[256],r[256],l2[256],r2[256];
static void prepare(sa_room_t *f,const sa_room_profile_t *p)
{
    SA_ROOM_Reset(f);
    SA_ROOM_SetProfile(f,p,-9,1);
    /* Settle the initial wet ramp before injecting the test signal. */
    for(int i=0;i<260;i++) SA_ROOM_Apply(f,NULL,l,r,256);
}
static double impulse(const sa_room_profile_t *p,double *corr,int *first)
{
    prepare(&room,p);
    double el=0,er=0,lr=0,late=0;
    *first=-1;
    for(int j=0;j<440;j++)
    {
        memset(in,0,sizeof(in));if(!j) in[0]=1;
        SA_ROOM_Apply(&room,in,l,r,256);
        for(int i=0;i<256;i++)
        {
            int n=j*256+i;
            double x=l[i],y=r[i];
            if(*first<0 && (x!=0 || y!=0)) *first=n;
            el+=x*x;er+=y*y;lr+=x*y;
            if(n>SA_ROOM_RATE/2) late+=x*x+y*y;
        }
    }
    *corr=lr/sqrt(el*er);
    return late;
}

static double spectral_decay(const sa_room_profile_t *p,int hz)
{
    prepare(&room,p);
    double near=0,late=0;
    for(int j=0;j<250;j++)
    {
        for(int i=0;i<256;i++)
        {
            int n=j*256+i;
            float fade=fminf(1,fmaxf(0,(22050-n)/441.0f));
            in[i]=n<22050?(float)(sin(2*PI*hz*n/SA_ROOM_RATE)*.1*fade):0;
        }
        SA_ROOM_Apply(&room,in,l,r,256);
        for(int i=0;i<256;i++)
        {
            int n=j*256+i;
            double e=(double)l[i]*l[i]+(double)r[i]*r[i];
            if(n>=22050 && n<26460) near+=e;
            if(n>=30870 && n<35280) late+=e;
        }
    }
    return late/fmax(near,1e-30);
}

/* Inject a synthetic player event through the actual eligibility and
 * stereo-fold functions, then run the unchanged room FDN to its tail. */
static double local_tail(const sa_room_profile_t *p,sa_room_event_t event,
    int local_flag,int isolated,float db)
{
    prepare(&room,p);
    const int eligible=SA_ROOM_LocalEligible(1,0,local_flag,0,isolated,event,1);
    const float weight=SA_ROOM_LocalWeight(db);
    double energy=0;
    for(int j=0;j<190;j++)
    {
        for(int n=0;n<256;n++)
            in[n]=(j==0 && n==0 && eligible)?SA_ROOM_LocalSample(16384,16384,weight):0;
        SA_ROOM_Apply(&room,in,l,r,256);
        for(int n=0;n<256;n++) energy+=(double)l[n]*l[n]+(double)r[n]*r[n];
    }
    return energy;
}

int main(void)
{
    const float origin[3]={0,0,0};
    scene_t sc={{80,70,50},0,0};
    sa_room_profile_t small,big,open,floor,invalid;
    CHECK(SA_ROOM_Estimate(origin,trace,&sc,&small));
    CHECK(small.valid && small.hits==26 && sc.calls==26 && small.enclosure==1);
    CHECK(fabsf(small.span_m[0]-4.064f)<.001f);
    CHECK(small.rt60[0]>small.rt60[1] && small.rt60[1]>small.rt60[2]);
    for(int k=0;k<3;k++) sc.half[k]*=4;
    sc.calls=0;
    CHECK(SA_ROOM_Estimate(origin,trace,&sc,&big));
    CHECK(sc.calls==26 && big.mean_m>small.mean_m*3.9f && big.rt60[1]>small.rt60[1]*2);
    sc.mode=1;sc.calls=0;
    CHECK(SA_ROOM_Estimate(origin,trace,&sc,&open) && open.hits==0 && open.wet==0 && sc.calls==26);
    sc.mode=2;sc.calls=0;
    CHECK(SA_ROOM_Estimate(origin,trace,&sc,&floor) && floor.hits==9 && floor.wet<small.wet*.25f);
    sc.mode=3;
    CHECK(!SA_ROOM_Estimate(origin,trace,&sc,&invalid) && !invalid.valid);
    printf("Compact room: mean %.2f m, RT60 %.2f / %.2f / %.2f s, wet %.2f\n",small.mean_m,small.rt60[0],small.rt60[1],small.rt60[2],small.wet);
    printf("Large room: mean %.2f m, RT60 %.2f / %.2f / %.2f s, wet %.2f\n",big.mean_m,big.rt60[0],big.rt60[1],big.rt60[2],big.wet);
    printf("Open ground: %d/%d hits, wet %.3f; no walls: wet %.3f\n",floor.hits,floor.rays,floor.wet,open.wet);

    double cs,cb;int fs,fb;
    double es=impulse(&small,&cs,&fs),eb=impulse(&big,&cb,&fb);
    CHECK(fs>=1307 && fb==fs && isfinite(cs) && isfinite(cb));
    CHECK(fabs(cs)<.85 && fabs(cb)<.85 && eb>es*5 && es>0);
    printf("Impulse first wet %.2f ms; L/R correlations %.3f / %.3f, late energy ratio %.1f\n",fs/44.1,cs,cb,eb/es);
    double low=spectral_decay(&big,150),high=spectral_decay(&big,6000);
    printf("Late/early tail energy ratio at 150/6000 Hz: %.6f / %.6f\n",low,high);
    CHECK(isfinite(low) && isfinite(high) && low>high*3);

    /* Abrupt geometry change is a target change, not a delay reset.
     * Compare against untouched state for the first sample, and check
     * bounded gain deltas and output on a long noise/decay stress test. */
    prepare(&room,&big);
    float peak=0;unsigned int rng=1;
    for(int j=0;j<440;j++)
    {
        for(int i=0;i<256;i++){
            rng=1664525u*rng+1013904223u;
            in[i]=(float)(rng>>8)/8388608.0f-1;
        }
        SA_ROOM_Apply(&room,in,l,r,256);
        for(int i=0;i<256;i++){
            CHECK(isfinite(l[i]) && isfinite(r[i]));
            peak=fmaxf(peak,fmaxf(fabsf(l[i]),fabsf(r[i])));
        }
    }
    CHECK(peak<3.0f);
    other=room;
    float wet=room.wet,g=room.gain[0][0];
    int old_pos=room.pos[0];
    SA_ROOM_SetProfile(&room,&open,-9,1);
    CHECK(room.pos[0]==old_pos && room.wet==wet && room.gain[0][0]==g);
    SA_ROOM_Apply(&room,in,l,r,1);
    SA_ROOM_Apply(&other,in,l2,r2,1);
    CHECK(fabsf(l[0]-l2[0])<.001 && fabsf(r[0]-r2[0])<.001);
    CHECK(room.wet<wet && room.wet>wet*.999 && fabsf(room.gain[0][0]-g)<.0001f);
    for(int j=0;j<700;j++) SA_ROOM_Apply(&room,NULL,l,r,256);
    CHECK(room.wet<.00001f);
    SA_ROOM_Reset(&room);
    SA_ROOM_Apply(&room,NULL,l,r,256);
    for(int i=0;i<256;i++) CHECK(l[i]==0 && r[i]==0);
    printf("Stress test peak %.3f; smooth geometry change, tail convergence, reset silence pass\n",peak);
    /* Exact policy coverage: all exclusions take precedence, AUTO requires
     * attenuation, weapon/body/item are deliberate physical channels. */
    int cases=0;
    for(int owned=0;owned<=1;owned++)
      for(int ambient=0;ambient<=1;ambient++)
        for(int ui=0;ui<=1;ui++)
          for(int sentence=0;sentence<=1;sentence++)
            for(int isolated=0;isolated<=1;isolated++)
              for(int event=SA_ROOM_EVENT_OTHER;event<=SA_ROOM_EVENT_AUTO;event++)
                for(int atten=0;atten<=1;atten++)
                {
                    const int want=owned && !ambient && !ui && !sentence && !isolated &&
                        (event==SA_ROOM_EVENT_WEAPON || event==SA_ROOM_EVENT_BODY ||
                         event==SA_ROOM_EVENT_ITEM || (event==SA_ROOM_EVENT_AUTO && atten));
                    CHECK(SA_ROOM_LocalEligible(owned,ambient,ui,sentence,isolated,
                        (sa_room_event_t)event,atten)==want);
                    cases++;
                }
    CHECK(!SA_ROOM_LocalEligible(1,0,0,0,0,(sa_room_event_t)99,1));
    CHECK(fabsf(SA_ROOM_LocalWeight(-6)-.5011872f)<.00001f);
    CHECK(SA_ROOM_LocalWeight(9)==1 && SA_ROOM_LocalWeight(-100)==SA_ROOM_LocalWeight(-30));
    CHECK(SA_ROOM_LocalSample(32768,32768,1)==1);
    CHECK(SA_ROOM_LocalSample(32768,0,1)==.5f);
    CHECK(SA_ROOM_LocalSample(32768,-32768,1)==0);
    CHECK(SA_ROOM_LocalSample(-16384,-16384,1)==-.5f);
    const double full=local_tail(&big,SA_ROOM_EVENT_WEAPON,0,0,0);
    const double trim=local_tail(&big,SA_ROOM_EVENT_BODY,0,0,-6);
    CHECK(full>0 && fabs(10*log10(trim/full)+6)<.01);
    CHECK(local_tail(&big,SA_ROOM_EVENT_WEAPON,1,0,0)==0);
    CHECK(local_tail(&big,SA_ROOM_EVENT_BODY,0,1,0)==0);
    CHECK(local_tail(&big,SA_ROOM_EVENT_OTHER,0,0,0)==0);
    printf("Player room send: %d policy cases; measured tail trim %.2f dB; UI, isolation and non-event silence pass\n",
        cases,10*log10(trim/full));
    puts("PASS: 26-ray profile, enclosure/open-space attenuation, spectral late decay, decorrelation, fixed-delay transitions and local routing");
    return 0;
}
