/* Original procedural acoustic test signals. GPL-3.0-or-later. */
#ifndef SA_DIAG_SIGNAL_H
#define SA_DIAG_SIGNAL_H
#include <stdint.h>
#define SA_DIAG_RATE 44100
#define SA_DIAG_SAMPLES (SA_DIAG_RATE * 4)
typedef enum { SA_DIAG_NOISE, SA_DIAG_PULSE } sa_diag_mode_t;
/* Generate a deterministic 4-second, 16-bit mono, looping test signal.
 * The caller supplies SA_DIAG_SAMPLES entries. No assets or allocations. */
void SA_Diag_Generate(int16_t *out, sa_diag_mode_t mode);
#endif
