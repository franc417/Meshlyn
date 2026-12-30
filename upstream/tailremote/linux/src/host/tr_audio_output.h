/* Meshlyn: where the computer's sound plays while a viewer is connected. */
#ifndef TR_AUDIO_OUTPUT_H
#define TR_AUDIO_OUTPUT_H

#include <stdbool.h>

/* A viewer that chose "phone only" holds the computer's speakers muted. `held` is that
 * viewer's own flag. When the last viewer lets go, the speakers return to the state
 * they were in before. The sound is still captured and sent while muted. */
void tr_audio_output_set(bool *held, bool phone_only);

/* Let go for every viewer, for host shutdown. */
void tr_audio_output_restore(void);

#endif
