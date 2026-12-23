/*
 * ok-de-session: minimal X11 session launcher.
 * Directly hands the session over to ok-de-shell-session in the same
 * installation directory (or on PATH). It does not use Xfce/GTK/GLib.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

int main(int argc, char **argv)
{
    (void)argc;
    char exe[PATH_MAX];
    ssize_t n = readlink("/proc/self/exe", exe, sizeof(exe) - 1);
    if (n > 0) {
        exe[n] = '\0';
        char *slash = strrchr(exe, '/');
        if (slash) {
            *slash = '\0';
            char script[PATH_MAX];
            if (snprintf(script, sizeof(script), "%s/ok-de-shell-session", exe) < (int)sizeof(script)) {
                execv(script, argv);
                if (errno != ENOENT)
                    fprintf(stderr, "ok-de-session: cannot exec %s: %s\n", script, strerror(errno));
            }
        }
    }
    execvp("ok-de-shell-session", argv);
    fprintf(stderr, "ok-de-session: cannot find ok-de-shell-session: %s\n", strerror(errno));
    return 1;
}
