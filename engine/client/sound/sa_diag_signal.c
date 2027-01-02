/* Original procedural acoustic test signals. GPL-3.0-or-later. */
#include "sa_diag_signal.h"
#include <math.h>
#include <stddef.h>

typedef struct { uint32_t rng; float slow, fast; } noise_state_t;
static float next_noise(noise_state_t *s)
{
    s->rng ^= s->rng << 13;
    s->rng ^= s->rng >> 17;
    s->rng ^= s->rng << 5;
    float white = ((float)(s->rng >> 8) * (1.0f / 8388608.0f)) - 1.0f;
    /* A broad spectrum with extra low/mid content for wall tests. */
    s->slow += 0.035f * (white - s->slow);
    s->fast += 0.30f * (white - s->fast);
    return 0.10f*white + 0.21f*s->fast + 0.475f*s->slow;
}
static int16_t quantize(float v)
{
    if(v > 0.42f) v = 0.42f;
    if(v < -0.42f) v = -0.42f;
    return (int16_t)(v*32767.0f);
}
void SA_Diag_Generate(int16_t *out, sa_diag_mode_t mode)
{
    noise_state_t s = { 0x97a465bdu, 0.0f, 0.0f };
    const int fade = SA_DIAG_RATE / 20;
    const int burst = SA_DIAG_RATE / 25; /* 40 ms, once per second */
    if(!out) return;
    for(int n=0; n<SA_DIAG_RATE/10; ++n) (void)next_noise(&s);
    for(int n=0; n<SA_DIAG_SAMPLES; ++n)
    {
        float x = next_noise(&s);
        if(mode == SA_DIAG_PULSE)
        {
            int p = n % SA_DIAG_RATE;
            if(p < burst)
            {
                /* Raised-cosine pulse avoids a hard digital step. */
                float env = 0.5f - 0.5f*cosf(6.28318530718f*p/(burst-1));
                x *= env;
            }
            else x = 0.0f;
        }
        out[n] = quantize(x);
    }
    if(mode == SA_DIAG_NOISE)
    {
        /* Continue the same pseudorandom stream past the end and overlap
         * it into the beginning. Across the wrap the stream is continuous. */
        for(int n=0; n<fade; ++n)
        {
            float t = (float)n/(fade-1);
            t = t*t*(3.0f-2.0f*t);
            float continuation = next_noise(&s);
            out[n] = quantize(t*(out[n]/32767.0f)+(1.0f-t)*continuation);
        }
    }
}
