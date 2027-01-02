/* Native bridge smoke test: generated impulses only, no game content. */
#include "sa_binaural.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define CHECK(x) do { if(!(x)) { fprintf(stderr, "FAIL line %d: %s (%s)\n", __LINE__, #x, SA_Error()); return 1; } } while(0)

static float input[SA_FRAME], left[SA_FRAME], right[SA_FRAME];
static double energy(const float *s)
{
    double e=0;
    for(int i=0;i<SA_FRAME;++i) {
        if(!isfinite(s[i])) return NAN;
        e += (double)s[i]*s[i];
    }
    return e;
}

static int direction_energy(int voice, const float direction[3], double *el, double *er)
{
    SA_Reset(voice);
    memset(input,0,sizeof(input));
    input[0]=0.25f;
    SA_Apply(voice,direction,input,left,right);
    *el=energy(left);
    *er=energy(right);
    memset(input,0,sizeof(input));
    for(int n=0;n<4;++n) {
        SA_Apply(voice,direction,input,left,right);
        *el+=energy(left);
        *er+=energy(right);
    }
    return isfinite(*el) && isfinite(*er);
}

int main(int argc,char **argv)
{
    const float front[3]={0,0,-1}, ldir[3]={-1,0,0}, rdir[3]={1,0,0};
    double fl,fr,ll,lr,rl,rr;
    if(argc!=2) { fprintf(stderr,"usage: phase2a_hrtf_test absolute_sdk_library\n"); return 2; }
    CHECK(!SA_Open("Z:/nonexistent/phonon.dll",44100,2));
    CHECK(!SA_Open(argv[1],48000,2));
    clock_t start=clock();
    CHECK(SA_Open(argv[1],44100,736));
    printf("736 direct/diffraction/reflection voices initialized in %.3f s\n",(double)(clock()-start)/CLOCKS_PER_SEC);
    CHECK(direction_energy(0,front,&fl,&fr));
    CHECK(direction_energy(1,ldir,&ll,&lr));
    CHECK(direction_energy(2,rdir,&rl,&rr));
    printf("front L/R=%g/%g; left=%g/%g; right=%g/%g\n",fl,fr,ll,lr,rl,rr);
    CHECK(fl>1e-8 && fr>1e-8 && ll>lr && rr>rl);
    CHECK(fabs(fl-fr)/(fl+fr)<0.35);
    CHECK(fabs(ll-rr)/(ll+rr)<0.35);
    SA_Reset(0); SA_Reset(1);
    memset(input,0,sizeof(input)); input[SA_FRAME-1]=0.5f;
    CHECK(SA_Apply(0,front,input,left,right));
    memset(input,0,sizeof(input));
    SA_Apply(1,front,input,left,right);
    CHECK(energy(left)+energy(right)<1e-12);
    SA_Apply(0,front,input,left,right);
    CHECK(energy(left)+energy(right)>1e-8);
    SA_Reset(0);
    SA_Apply(0,front,input,left,right);
    CHECK(energy(left)+energy(right)<1e-12);
    /* Continuous, source-relative rotation should remain finite. */
    for(int b=0;b<720;++b) {
        float a=(float)b*0.01745329252f;
        float dir[3]={sinf(a),0,-cosf(a)};
        for(int i=0;i<SA_FRAME;++i) input[i]=0.1f*sinf((b*SA_FRAME+i)*0.073f);
        SA_Apply(3,dir,input,left,right);
        CHECK(isfinite(energy(left)+energy(right)));
        CHECK(energy(left)+energy(right)<100.0);
    }
    /* Direct and secondary voices must have independent convolution state. */
    CHECK(direction_energy(639,ldir,&ll,&lr));
    CHECK(ll>lr);
    SA_Reset(0); SA_Reset(639);
    memset(input,0,sizeof(input)); input[SA_FRAME-1]=0.5f;
    CHECK(SA_Apply(639,rdir,input,left,right));
    memset(input,0,sizeof(input));
    SA_Apply(0,front,input,left,right);
    CHECK(energy(left)+energy(right)<1e-12);
    SA_Apply(639,rdir,input,left,right);
    CHECK(energy(left)+energy(right)>1e-8);
    CHECK(direction_energy(735,rdir,&rl,&rr));
    CHECK(rr>rl);
    SA_Reset(639); SA_Reset(735);
    memset(input,0,sizeof(input)); input[SA_FRAME-1]=0.5f;
    CHECK(SA_Apply(735,ldir,input,left,right));
    memset(input,0,sizeof(input));
    SA_Apply(639,rdir,input,left,right);
    CHECK(energy(left)+energy(right)<1e-12);
    SA_Apply(735,ldir,input,left,right);
    CHECK(energy(left)+energy(right)>1e-8);
    SA_Close();
    SA_Close();
    CHECK(SA_Open(argv[1],44100,2));
    SA_Close();
#ifdef _WIN32
    CHECK(SA_Open(NULL,44100,2));
    SA_Close();
#endif
    puts("PASS: native API, left/right, tail, isolation, reset, moving source, fallback and reopen");
    return 0;
}


