/* Synthetic tests for the actual direct-occlusion DSP and ray bundle.
 * No game content, assets or scene dependency. */
#include "sa_occlusion.h"
#include <stdio.h>
#include <math.h>
#include <string.h>

#define CHECK(x) do { if(!(x)) { fprintf(stderr,"FAIL line %d: %s\n",__LINE__,#x); return 1; } } while(0)
#define RATE 44100
#define BLOCK 256
#define PI 3.14159265358979323846

typedef struct { int mode, calls; float gap; } scene_t;
static int trace(const float a[3], const float b[3], void *user)
{
    scene_t *s = user;
    s->calls++;
    if(s->mode == 0) return 1;
    if(s->mode == 1) return 0;
    /* Original synthetic wall at x=0, an aperture within |y|<gap. */
    if((a[0]<0 && b[0]>0) || (a[0]>0 && b[0]<0))
    {
        float t = -a[0]/(b[0]-a[0]);
        float y = a[1]+t*(b[1]-a[1]);
        return fabsf(y)<s->gap;
    }
    return 1;
}

static double tone_gain(int hz, float visibility)
{
    sa_occ_filter_t filter = {0};
    float buf[BLOCK];
    double before=0, after=0;
    SA_OCC_SetVisibility(&filter,visibility,1);
    for(int b=0;b<240;b++)
    {
        for(int i=0;i<BLOCK;i++)
        {
            float x=(float)sin(2.0*PI*hz*(b*BLOCK+i)/RATE)*0.25f;
            buf[i]=x;
            if(b>12) before+=(double)x*x;
        }
        SA_OCC_Apply(&filter,buf,BLOCK);
        if(b>12) for(int i=0;i<BLOCK;i++)
            after+=(double)buf[i]*buf[i];
    }
    return sqrt(after/before);
}

int main(void)
{
    const float a[3]={-30,0,5}, b[3]={30,0,5}, c[3]={-30,10,5}, d[3]={30,10,5};
    const float vert[3]={-30,0,85};
    scene_t sc={0,0,3.0f};
    float buf[BLOCK], copy[BLOCK];
    sa_occ_filter_t f={0}, independent={0};
    CHECK(SA_OCC_Visibility(a,b,6,trace,&sc)==1 && sc.calls==5);
    sc.mode=1; sc.calls=0;
    CHECK(SA_OCC_Visibility(a,b,6,trace,&sc)==0 && sc.calls==5);
    CHECK(SA_OCC_Visibility(a,vert,6,trace,&sc)==0);
    sc.mode=2; sc.calls=0;
    float part=SA_OCC_Visibility(a,b,6,trace,&sc);
    CHECK(part>0 && part<1 && sc.calls==5);
    CHECK(SA_OCC_Visibility(c,d,6,trace,&sc)==0);
    CHECK(fabsf(SA_OCC_Visibility(b,a,6,trace,&sc)-part)<1e-6f);
    sc.gap=10; CHECK(SA_OCC_Visibility(a,b,6,trace,&sc)==1);
    sc.gap=0; CHECK(SA_OCC_Visibility(a,b,6,trace,&sc)==0);
    printf("Aperture clear fraction %.3f; full-open/closed and vertical ray tests pass\n",part);
    double low=tone_gain(120,0),mid=tone_gain(1000,0),high=tone_gain(6000,0);
    printf("Fully blocked gains @120/1000/6000 Hz: %.5f %.5f %.5f (%.1f / %.1f / %.1f dB)\n",
        low,mid,high,20*log10(low),20*log10(mid),20*log10(high));
    CHECK(low>0.06 && low<0.16 && mid<low*0.5 && high<mid*0.5 && high>0.001);
    CHECK(tone_gain(1000,0.5f)>mid && tone_gain(1000,0.5f)<0.65);
    for(int i=0;i<BLOCK;i++) copy[i]=buf[i]=(float)sin(i*.3)*0.2f;
    SA_OCC_Apply(&f,buf,BLOCK);
    CHECK(memcmp(buf,copy,sizeof(buf))==0);
    /* Toggle while carrying steady audio. Check the sample-domain envelope,
     * including closing/opening and repeated doorway crossings. */
    float prev=0.25f, max_jump=0;
    for(int bidx=0;bidx<450;bidx++)
    {
        if(bidx%30==0) SA_OCC_SetVisibility(&f, (bidx/30)%2 ? 1.0f : 0.0f, 0);
        for(int i=0;i<BLOCK;i++) buf[i]=0.25f;
        SA_OCC_Apply(&f,buf,BLOCK);
        for(int i=0;i<BLOCK;i++)
        {
            float jump=fabsf(buf[i]-prev);
            if(jump>max_jump) max_jump=jump;
            CHECK(isfinite(buf[i]) && buf[i]>=0 && buf[i]<=0.251f);
            prev=buf[i];
        }
    }
    CHECK(max_jump<0.002f);
    SA_OCC_SetVisibility(&f,1,0);
    for(int bidx=0;bidx<220;bidx++)
    {
        memcpy(buf,copy,sizeof(buf));
        SA_OCC_Apply(&f,buf,BLOCK);
    }
    CHECK(memcmp(buf,copy,sizeof(buf))==0);
    SA_OCC_SetVisibility(&f,0,1);
    memset(buf,0,sizeof(buf)); buf[0]=1;
    SA_OCC_Apply(&f,buf,BLOCK);
    memset(buf,0,sizeof(buf));
    SA_OCC_Apply(&independent,buf,BLOCK);
    for(int i=0;i<BLOCK;i++) CHECK(buf[i]==0);
    printf("Max sample jump on constant signal during repeated coverage changes: %.8f\n",max_jump);
    puts("PASS: ray coverage, directional invariance, three bands, smoothing, unity bypass and isolation");
    return 0;
}
