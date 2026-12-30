/* Meshlyn: mute or restore the computer's default sound output. */
#include "host/tr_audio_output.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER;
static int g_holds = 0;
static bool g_muted_by_us = false;

/* The commands are fixed strings: nothing from the network reaches the shell. */
static bool command_output(const char *command, char *out, size_t cap) {
    FILE *fp = popen(command, "r");
    if (!fp) return false;
    size_t n = fread(out, 1, cap - 1, fp);
    out[n] = '\0';
    return pclose(fp) == 0;
}

static bool sink_is_muted(bool *muted) {
    char out[256];
    if (command_output("wpctl get-volume @DEFAULT_AUDIO_SINK@ 2>/dev/null", out, sizeof(out))) {
        *muted = strstr(out, "[MUTED]") != NULL;
        return true;
    }
    if (command_output("LC_ALL=C pactl get-sink-mute @DEFAULT_SINK@ 2>/dev/null", out, sizeof(out))) {
        *muted = strstr(out, "yes") != NULL;
        return true;
    }
    return false;
}

static void sink_set_muted(bool muted) {
    char out[64];
    bool ok = command_output(muted ? "wpctl set-mute @DEFAULT_AUDIO_SINK@ 1 2>/dev/null"
                                   : "wpctl set-mute @DEFAULT_AUDIO_SINK@ 0 2>/dev/null",
                             out, sizeof(out));
    if (!ok) {
        ok = command_output(muted ? "pactl set-sink-mute @DEFAULT_SINK@ 1 2>/dev/null"
                                  : "pactl set-sink-mute @DEFAULT_SINK@ 0 2>/dev/null",
                            out, sizeof(out));
    }
    if (!ok) fprintf(stderr, "[audio] could not change the computer's mute state\n");
}

/* Call with g_mu held. */
static void apply_locked(void) {
    if (g_holds > 0 && !g_muted_by_us) {
        bool already = false;
        /* A computer that was already muted is left alone, and stays muted afterwards. */
        if (sink_is_muted(&already) && !already) {
            sink_set_muted(true);
            g_muted_by_us = true;
        }
    } else if (g_holds == 0 && g_muted_by_us) {
        sink_set_muted(false);
        g_muted_by_us = false;
    }
}

void tr_audio_output_set(bool *held, bool phone_only) {
    if (!held) return;
    pthread_mutex_lock(&g_mu);
    if (*held != phone_only) {
        *held = phone_only;
        g_holds += phone_only ? 1 : -1;
        if (g_holds < 0) g_holds = 0;
        apply_locked();
    }
    pthread_mutex_unlock(&g_mu);
}

void tr_audio_output_restore(void) {
    pthread_mutex_lock(&g_mu);
    g_holds = 0;
    apply_locked();
    pthread_mutex_unlock(&g_mu);
}
