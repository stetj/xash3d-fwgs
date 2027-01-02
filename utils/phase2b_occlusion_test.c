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

/* Return samples required for the low-band target to reach 90% of a
 * step, and verify max adjacent sample step on a steady input. */
static int response_step(int fast,int opening,float *max_step)
{
    sa_occ_filter_t f={0};
    float x=0.25f,prev,initial,target;
    SA_OCC_SetVisibility(&f,opening?0.0f:1.0f,1);
    for(int i=0;i<4096;i++) {x=0.25f;SA_OCC_ApplyResponse(&f,&x,1,fast);}
    prev=x;initial=f.gain[0];
    SA_OCC_SetVisibility(&f,opening?1.0f:0.0f,0);
    target=f.target[0];
    int crossing=0;
    for(int n=1;n<16000;n++)
    {
        x=0.25f;SA_OCC_ApplyResponse(&f,&x,1,fast);
        *max_step=fmaxf(*max_step,fabsf(x-prev));prev=x;
        if(!crossing && fabsf(f.gain[0]-target)<=0.1f*fabsf(initial-target)) crossing=n;
    }
    return crossing;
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
    float old_jump=0,fast_jump=0;
    int lc=response_step(0,0,&old_jump),lo=response_step(0,1,&old_jump);
    int fc=response_step(1,0,&fast_jump),fo=response_step(1,1,&fast_jump);
    CHECK(lc>3500 && lc<3650 && lo>6000 && lo<6200);
    CHECK(fc>1150 && fc<1300 && fo>1750 && fo<1900);
    CHECK(fast_jump<0.002f);
    printf("90%% gain step close/open: baseline %.1f/%.1f ms, responsive %.1f/%.1f ms, max sample step %.8f\n",
        lc/44.1,lo/44.1,fc/44.1,fo/44.1,fast_jump);
    const float still[3]={0,0,0}, moved[3]={4,0,0}, emitter[3]={50,0,0};
    CHECK(!SA_OCC_ProbeDue(1.010,1,1,0,.05,.020,.008,3,moved,emitter,still,emitter));
    CHECK(SA_OCC_ProbeDue(1.051,1,1,0,.05,.020,.008,3,still,emitter,still,emitter));
    CHECK(!SA_OCC_ProbeDue(1.007,1,1,1,.05,.020,.008,3,moved,emitter,still,emitter));
    CHECK(SA_OCC_ProbeDue(1.010,1,1,1,.05,.020,.008,3,moved,emitter,still,emitter));
    CHECK(!SA_OCC_ProbeDue(1.010,1,1,1,.05,.020,.008,3,still,emitter,still,emitter));
    CHECK(SA_OCC_ProbeDue(1.021,1,1,1,.05,.020,.008,3,still,emitter,still,emitter));
    CHECK(SA_OCC_ProbeDue(0.5,1,1,1,.05,.020,.008,3,still,emitter,still,emitter));
    CHECK(SA_OCC_ProbeDue(1,1,0,1,.05,.020,.008,3,still,emitter,still,emitter));
    /* Translate across an aperture boundary; compare raw visibility steps
     * without mistaking a slower temporal response for finer coverage. */
    sc.mode=2;sc.gap=10;
    sa_occ_edge_t edge={0};
    float old_prev=1,edge_prev=1,legacy_jump=0,edge_jump=0;
    int witnessed=0;
    for(int j=0;j<=224;j++)
    {
        float y=j*0.125f,la[3]={-30,y,5},sb[3]={30,y,5};
        float old=SA_OCC_Visibility(la,sb,6,trace,&sc);
        sc.calls=0;
        SA_OCC_EdgeVisibility(la,sb,10,edge_prev>0 && edge_prev<1,trace,&sc,&edge);
        CHECK(edge.rays==sc.calls && (edge.rays==5 || edge.rays==17));
        CHECK(edge.visibility>=0 && edge.visibility<=1);
        if(edge.centre_clear && edge.witness_valid) witnessed=1;
        legacy_jump=fmaxf(legacy_jump,fabsf(old-old_prev));
        edge_jump=fmaxf(edge_jump,fabsf(edge.visibility-edge_prev));
        old_prev=old; edge_prev=edge.visibility;
    }
    CHECK(witnessed && edge_prev==0 && old_prev==0);
    CHECK(edge_jump<legacy_jump && edge_jump<=0.30f);
    printf("Largest raw visibility step across aperture: original %.3f, adaptive %.3f\n",legacy_jump,edge_jump);
    sc.mode=0;sc.calls=0;
    SA_OCC_EdgeVisibility(a,b,10,0,trace,&sc,&edge);
    CHECK(edge.visibility==1 && edge.centre_clear && !edge.witness_valid && sc.calls==5);
    sc.mode=1;sc.calls=0;
    SA_OCC_EdgeVisibility(a,b,10,0,trace,&sc,&edge);
    CHECK(edge.visibility==0 && !edge.centre_clear && !edge.witness_valid && sc.calls==5);

    /* Matching opposite ramps should not introduce a gain hole/overshoot
     * when the two paths' targets change together. Test per-band states;
     * this is not a claim about coherent binaural signal summation. */
    sa_occ_filter_t primary={0},secondary={0};
    const float silent[3]={0,0,0}, dif_gain[3]={.65f,.3f,.1f};
    SA_OCC_SetVisibility(&primary,1,1);
    SA_OCC_SetGains(&secondary,silent,1);
    SA_OCC_SetVisibility(&primary,0,0);
    SA_OCC_SetGains(&secondary,dif_gain,0);
    float min_sum=1,max_sum=0;
    for(int stage=0;stage<2;stage++)
    {
        if(stage) {
            SA_OCC_SetVisibility(&primary,1,0);
            SA_OCC_SetGains(&secondary,silent,0);
        }
        for(int j=0;j<16000;j++)
        {
            float x=.25f,z=.25f;
            SA_OCC_ApplyResponse(&primary,&x,1,1);
            SA_OCC_ApplyComplementary(&secondary,&z,1,1);
            for(int k=0;k<3;k++) {
                const float final[3]={.77f,.325f,.104f};
                float sum=primary.gain[k]+secondary.gain[k];
                CHECK(sum>=final[k]-.0003f && sum<=1.0003f);
            }
            float sum=primary.gain[0]+secondary.gain[0];
            min_sum=fminf(min_sum,sum);max_sum=fmaxf(max_sum,sum);
        }
    }
    printf("Complementary low-band gain envelope across both transitions: %.4f to %.4f\n",min_sum,max_sum);
    puts("PASS: ray coverage, directional invariance, three bands, smoothing, unity bypass, isolation and responsive probe/step policies");
    return 0;
}


