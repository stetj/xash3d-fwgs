/* Original procedural diagnostic signal verification. */
#include "sa_diag_signal.h"
#include <stdio.h>
#include <math.h>
#include <string.h>
#include <stdlib.h>
#define CHECK(x) do { if(!(x)) { fprintf(stderr,"FAIL line %d: %s\n",__LINE__,#x); return 1; } } while(0)
static int16_t a[SA_DIAG_SAMPLES], b[SA_DIAG_SAMPLES];

int main(void)
{
    SA_Diag_Generate(a,SA_DIAG_NOISE);
    SA_Diag_Generate(b,SA_DIAG_NOISE);
    CHECK(!memcmp(a,b,sizeof(a)));
    double energy=0, diff=0, avg=0, peak=0;
    for(int i=0;i<SA_DIAG_SAMPLES;i++)
    {
        double x=a[i]/32767.0, y=a[(i+1)%SA_DIAG_SAMPLES]/32767.0;
        energy+=x*x; diff+=(x-y)*(x-y); avg+=x;
        if(fabs(x)>peak) peak=fabs(x);
    }
    double rms=sqrt(energy/SA_DIAG_SAMPLES);
    printf("Noise RMS %.3f, peak %.3f, mean %.5f, seam delta %.3f\n",
        rms,peak,avg/SA_DIAG_SAMPLES,fabs((a[0]-a[SA_DIAG_SAMPLES-1])/32767.0));
    CHECK(rms>0.06 && rms<0.22 && peak<=0.421);
    CHECK(fabs(avg/SA_DIAG_SAMPLES)<0.02);
    CHECK(diff/energy>0.1 && diff/energy<2.0);
    CHECK(fabs((a[0]-a[SA_DIAG_SAMPLES-1])/32767.0)<0.6);
    SA_Diag_Generate(a,SA_DIAG_PULSE);
    int audible=0;
    for(int i=0;i<SA_DIAG_SAMPLES;i++)
    {
        if(a[i]) audible++;
        if(i%SA_DIAG_RATE>=SA_DIAG_RATE/25) CHECK(a[i]==0);
        CHECK(abs((int)a[i])<=13763);
    }
    CHECK(a[0]==0 && a[SA_DIAG_SAMPLES-1]==0);
    CHECK(audible>2000 && audible<SA_DIAG_SAMPLES/20);
    printf("Pulse: %d nonzero samples, 4 raised-cosine bursts with silence between\n",audible);
    puts("PASS: generated noise and pulse, deterministic, bounded levels and looping");
    return 0;
}
