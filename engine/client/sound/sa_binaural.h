/* Optional native Steam Audio bridge; GPL-3.0-or-later. */
#ifndef SA_BINAURAL_H
#define SA_BINAURAL_H

#define SA_FRAME 256

/* Single mixer-thread instance. Open/close outside the audio mixer.
 * An absolute UTF-8 library path is required, or NULL on Windows to load
 * phonon.dll exclusively from the executable directory. */
int SA_Open(const char *path, int rate, int voices);
void SA_Close(void);
const char *SA_Error(void);
void SA_Reset(int voice);
int SA_Apply(int voice, const float direction[3], float input[SA_FRAME],
    float left[SA_FRAME], float right[SA_FRAME]);

#endif
