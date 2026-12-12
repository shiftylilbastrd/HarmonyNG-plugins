/*
 * mantelmount_udp - Harmony-NG plugin for the MantelMount MM860 motorised TV mount.
 *
 * The mount takes short ASCII commands over UDP port 81, each ending in CR:
 *   MMR0..MMR9  recall Home (0) or preset M1..M9
 *   MMS1..MMS9  save the current position as preset 1..9
 *   MMJ0..MMJ4  jog: 0 stop, 1 right, 2 up, 3 left, 4 down
 *   MMQ         query status (not used here)
 * (Protocol as documented by github.com/midibach/ha-mantelmount-mm860 and
 * confirmed against a real MM860, firmware 563.)
 *
 * Harmony-NG hands the plugin one JSON datagram per key press on a UNIX
 * datagram socket (path in $HARMONY_SOCKET). This daemon maps the "command"
 * field to a mount command and sends it to the device's ip_address:port.
 *
 * Plugin commands: Home, M1..M9, Stop, SaveM1..SaveM9, JogUp/Down/Left/Right.
 * A raw command such as "MMR3" is also accepted (strictly MM[RSJ] + one digit).
 */
#define _POSIX_C_SOURCE 200809L
#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#define DEFAULT_PORT 81
#define JOG_RELEASE_MS 600

static volatile sig_atomic_t g_stop = 0;
static void on_signal(int s) { (void)s; g_stop = 1; }

static long long now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000LL + ts.tv_nsec / 1000000LL;
}

/* Find "key" in a flat-enough JSON string and return a pointer just past the colon. */
static const char *find_value(const char *json, const char *key)
{
    char pat[64];
    snprintf(pat, sizeof pat, "\"%s\"", key);
    const char *p = strstr(json, pat);
    if (!p) return NULL;
    p += strlen(pat);
    while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++;
    if (*p != ':') return NULL;
    p++;
    while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++;
    return p;
}

static int json_str(const char *json, const char *key, char *out, size_t outsz)
{
    const char *p = find_value(json, key);
    if (!p || *p != '"') return 0;
    p++;
    size_t n = 0;
    while (*p && *p != '"' && n + 1 < outsz) {
        if (*p == '\\' && p[1]) p++;
        out[n++] = *p++;
    }
    out[n] = '\0';
    return 1;
}

static int json_int(const char *json, const char *key, int *out)
{
    const char *p = find_value(json, key);
    if (!p) return 0;
    if (*p == '"') p++;
    char *end;
    long v = strtol(p, &end, 10);
    if (end == p) return 0;
    *out = (int)v;
    return 1;
}

/* Map a plugin command name to the mount's wire command (without the CR).
 * Returns 1 on success and fills wire (at least 8 bytes). jog is set to 1 for
 * jog commands so the caller can stop the motor on release. */
static int map_command(const char *cmd, char *wire, int *jog)
{
    *jog = 0;
    if (!strcmp(cmd, "Home")) { strcpy(wire, "MMR0"); return 1; }
    if (!strcmp(cmd, "Stop")) { strcpy(wire, "MMJ0"); return 1; }
    if ((cmd[0] == 'M' || cmd[0] == 'm') && cmd[1] >= '1' && cmd[1] <= '9' && !cmd[2]) {
        snprintf(wire, 8, "MMR%c", cmd[1]);
        return 1;
    }
    if (!strncmp(cmd, "SaveM", 5) && cmd[5] >= '1' && cmd[5] <= '9' && !cmd[6]) {
        snprintf(wire, 8, "MMS%c", cmd[5]);
        return 1;
    }
    if (!strcmp(cmd, "JogRight")) { strcpy(wire, "MMJ1"); *jog = 1; return 1; }
    if (!strcmp(cmd, "JogUp"))    { strcpy(wire, "MMJ2"); *jog = 1; return 1; }
    if (!strcmp(cmd, "JogLeft"))  { strcpy(wire, "MMJ3"); *jog = 1; return 1; }
    if (!strcmp(cmd, "JogDown"))  { strcpy(wire, "MMJ4"); *jog = 1; return 1; }
    /* raw passthrough, strictly MMR#, MMS# or MMJ# (never the query or anything longer) */
    if (cmd[0] == 'M' && cmd[1] == 'M' && (cmd[2] == 'R' || cmd[2] == 'S' || cmd[2] == 'J') &&
        cmd[3] >= '0' && cmd[3] <= '9' && !cmd[4]) {
        if (cmd[2] == 'S' && cmd[3] == '0') return 0;
        if (cmd[2] == 'J' && cmd[3] > '4') return 0;
        strcpy(wire, cmd);
        *jog = (cmd[2] == 'J' && cmd[3] != '0');
        return 1;
    }
    return 0;
}

static int send_udp(int usock, const char *ip, int port, const char *wire)
{
    struct sockaddr_in to;
    memset(&to, 0, sizeof to);
    to.sin_family = AF_INET;
    to.sin_port = htons((unsigned short)port);
    if (inet_pton(AF_INET, ip, &to.sin_addr) != 1) {
        fprintf(stderr, "mantelmount_udp: bad ip_address '%s'\n", ip);
        return -1;
    }
    char pkt[16];
    int n = snprintf(pkt, sizeof pkt, "%s\r", wire);
    if (sendto(usock, pkt, (size_t)n, 0, (struct sockaddr *)&to, sizeof to) < 0) {
        fprintf(stderr, "mantelmount_udp: sendto %s:%d failed: %s\n", ip, port, strerror(errno));
        return -1;
    }
    fprintf(stderr, "mantelmount_udp: %s -> %s:%d\n", wire, ip, port);
    return 0;
}

int main(int argc, char **argv)
{
    const char *path = (argc > 1 && argv[1][0]) ? argv[1] : getenv("HARMONY_SOCKET");
    if (!path || !*path) {
        fprintf(stderr, "mantelmount_udp: no socket path (argv[1] or $HARMONY_SOCKET)\n");
        return 2;
    }

    signal(SIGTERM, on_signal);
    signal(SIGINT, on_signal);
    signal(SIGPIPE, SIG_IGN);

    int in = socket(AF_UNIX, SOCK_DGRAM, 0);
    if (in < 0) { perror("socket(unix)"); return 1; }
    struct sockaddr_un sa;
    memset(&sa, 0, sizeof sa);
    sa.sun_family = AF_UNIX;
    if (strlen(path) >= sizeof sa.sun_path) {
        fprintf(stderr, "mantelmount_udp: socket path too long\n");
        return 1;
    }
    strcpy(sa.sun_path, path);
    unlink(path);
    if (bind(in, (struct sockaddr *)&sa, sizeof sa) < 0) { perror("bind"); return 1; }
    chmod(path, 0660);

    int out = socket(AF_INET, SOCK_DGRAM, 0);
    if (out < 0) { perror("socket(udp)"); return 1; }

    fprintf(stderr, "mantelmount_udp: listening on %s\n", path);

    /* the last jog command, so we can stop the motor if the key release is lost */
    int jog_active = 0;
    long long jog_last = 0;
    char jog_ip[64] = "";
    int jog_port = DEFAULT_PORT;

    while (!g_stop) {
        fd_set rf;
        FD_ZERO(&rf);
        FD_SET(in, &rf);
        struct timeval tv = {0, 100 * 1000};
        int r = select(in + 1, &rf, NULL, NULL, &tv);
        if (r < 0) {
            if (errno == EINTR) continue;
            perror("select");
            break;
        }

        if (jog_active && now_ms() - jog_last > JOG_RELEASE_MS) {
            send_udp(out, jog_ip, jog_port, "MMJ0");
            jog_active = 0;
        }
        if (r == 0) continue;

        char buf[2048];
        ssize_t n = recv(in, buf, sizeof buf - 1, 0);
        if (n <= 0) continue;
        buf[n] = '\0';

        char cmd[64] = "", action[16] = "tap", ip[64] = "";
        int port = DEFAULT_PORT;
        json_str(buf, "command", cmd, sizeof cmd);
        json_str(buf, "action", action, sizeof action);
        json_str(buf, "ip_address", ip, sizeof ip);
        if (!json_int(buf, "port", &port) || port < 1 || port > 65535) port = DEFAULT_PORT;
        if (!cmd[0]) continue;
        if (!ip[0]) {
            fprintf(stderr, "mantelmount_udp: '%s' ignored: no ip_address set on the device\n", cmd);
            continue;
        }

        char wire[16];
        int jog;
        if (!map_command(cmd, wire, &jog)) {
            fprintf(stderr, "mantelmount_udp: unknown command '%s'\n", cmd);
            continue;
        }

        if (jog) {
            if (!strcmp(action, "release")) {
                send_udp(out, ip, port, "MMJ0");
                jog_active = 0;
            } else if (!strcmp(action, "press") || !strcmp(action, "tap")) {
                send_udp(out, ip, port, wire);
                jog_active = 1;
                jog_last = now_ms();
                snprintf(jog_ip, sizeof jog_ip, "%s", ip);
                jog_port = port;
                /* a bare tap never gets a release: stop again after the hold window */
            } else if (!strcmp(action, "repeat")) {
                jog_last = now_ms();
                jog_active = 1;
                snprintf(jog_ip, sizeof jog_ip, "%s", ip);
                jog_port = port;
            }
            continue;
        }

        /* one-shot commands act on tap or press only */
        if (!strcmp(action, "tap") || !strcmp(action, "press"))
            send_udp(out, ip, port, wire);
    }

    unlink(path);
    fprintf(stderr, "mantelmount_udp: stopped\n");
    return 0;
}
