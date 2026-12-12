/* xbox-power: turn an Xbox One / Series X|S on over the local network.
 *
 * The console listens on UDP port 5050 (SmartGlass) for a small "power on" packet that holds its
 * Live Device ID ("FD00..."); it needs no sign-in. The console must be in Instant-On power mode.
 * Power off needs the authenticated SmartGlass protocol (or Microsoft's cloud) and is not done here.
 *
 *   PowerOn / Wake   send the power on packet (config "live_id"; empty: it is looked up with a
 *                    discovery request to the console's address first)
 *   pairing "Check"  looks the console up and fills in its Live ID
 *
 * Packet format as in OpenXbox/xbox-smartglass-core-python (MIT): type 0xDD02, payload length,
 * version 0, then the Live ID as a length-prefixed, NUL-terminated string.
 * Rules of the Hub (docs/PLUGINS.md in harmony-ng): foreground, one poll() loop, one-shot commands
 * act on tap or press only. Nothing is written to flash. */
#include "plugin.h"

#define ID "xbox-power"
#define DEFAULT_PORT 5050
#define REPLY_MS 1500

static int s_udp = -1;

/* A Live ID is "FD" plus 14 hex digits (16 characters) */
static int live_id_ok(const char *s) {
    size_t n = strlen(s);
    if (n < 8 || n > 40) return 0;
    for (size_t i = 0; i < n; i++)
        if (!((s[i] >= '0' && s[i] <= '9') || (s[i] >= 'A' && s[i] <= 'Z') || (s[i] >= 'a' && s[i] <= 'z'))) return 0;
    return 1;
}

static int udp_to(const struct in_addr *ip, int port, const unsigned char *pkt, size_t n) {
    struct sockaddr_in to;
    memset(&to, 0, sizeof(to));
    to.sin_family = AF_INET;
    to.sin_port = htons((uint16_t)port);
    to.sin_addr = *ip;
    return sendto(s_udp, pkt, n, 0, (struct sockaddr *)&to, sizeof(to)) == (ssize_t)n ? 0 : -1;
}

/* Discovery request to the console; the answer holds its certificate, whose subject is the Live ID.
 * Returns 0 and fills id, -1 without an answer. */
static int discover(const char *host, int port, char *id, size_t sz) {
    static const unsigned char req[] = { 0xDD, 0x00, 0x00, 0x0A, 0x00, 0x00,   /* type, length 10, version 0 */
                                         0x00, 0x00, 0x00, 0x00,               /* flags */
                                         0x00, 0x08,                           /* client type: Android */
                                         0x00, 0x00, 0x00, 0x02 };             /* versions 0..2 */
    struct in_addr ip;
    if (plg_resolve_ipv4(host, &ip) != 0) return -1;
    unsigned char junk[64];
    while (recv(s_udp, junk, sizeof(junk), MSG_DONTWAIT) > 0) {
    }
    if (udp_to(&ip, port, req, sizeof(req)) != 0) return -1;
    uint64_t end = plg_mono_ms() + REPLY_MS;
    unsigned char buf[2048];
    for (;;) {
        uint64_t now = plg_mono_ms();
        if (now >= end) return -1;
        struct pollfd p = { .fd = s_udp, .events = POLLIN };
        if (poll(&p, 1, (int)(end - now)) <= 0) return -1;
        ssize_t n = recv(s_udp, buf, sizeof(buf), 0);
        if (n < 6 || buf[0] != 0xDD || buf[1] != 0x01) continue;
        /* the Live ID: "FD" and 14 hex digits somewhere in the certificate */
        for (ssize_t i = 0; i + 16 <= n; i++) {
            if (buf[i] != 'F' || buf[i + 1] != 'D') continue;
            int ok = 1;
            for (int k = 2; k < 16; k++) {
                unsigned char c = buf[i + k];
                if (!((c >= '0' && c <= '9') || (c >= 'A' && c <= 'F'))) { ok = 0; break; }
            }
            if (ok && sz > 16) {
                memcpy(id, buf + i, 16);
                id[16] = '\0';
                return 0;
            }
        }
        return -1; /* an answer without a Live ID */
    }
}

/* The power on packet: to the console and to the broadcast address, twice (as the reference does) */
static int power_on(const char *host, int port, const char *id) {
    unsigned char pkt[96];
    size_t idlen = strlen(id);
    size_t payload = 2 + idlen + 1;
    if (6 + payload > sizeof(pkt)) return -1;
    pkt[0] = 0xDD; pkt[1] = 0x02;
    pkt[2] = (unsigned char)(payload >> 8); pkt[3] = (unsigned char)payload;
    pkt[4] = 0x00; pkt[5] = 0x00;
    pkt[6] = (unsigned char)(idlen >> 8); pkt[7] = (unsigned char)idlen;
    memcpy(pkt + 8, id, idlen);
    pkt[8 + idlen] = 0x00;
    struct in_addr ip, bc;
    int sent = -1;
    if (plg_resolve_ipv4(host, &ip) != 0) return -1;
    bc.s_addr = htonl(INADDR_BROADCAST);
    for (int i = 0; i < 2; i++) {
        if (udp_to(&ip, port, pkt, 6 + payload) == 0) sent = 0;
        udp_to(&bc, port, pkt, 6 + payload);
        usleep(100 * 1000);
    }
    return sent;
}

static void pair_check(const char *host, int port) {
    if (!host[0]) {
        plg_status(ID, 0, "start_pair", "error", "Enter the console's IP address first", "");
        return;
    }
    char id[40], cfg[96], msg[96];
    if (discover(host, port, id, sizeof(id)) != 0) {
        plg_status(ID, 0, "start_pair", "error", "No answer from the console (is it on, and on this network?)", "");
        return;
    }
    snprintf(cfg, sizeof(cfg), "\"live_id\": \"%s\"", id);
    snprintf(msg, sizeof(msg), "Xbox found (Live ID %s)", id);
    plg_status(ID, 1, "start_pair", "done", msg, cfg);
}

static void handle(const char *buf) {
    plg_msg_t m;
    plg_parse(buf, &m);
    int port = (int)plg_json_int(buf, "port", DEFAULT_PORT);
    if (port < 1 || port > 65535) port = DEFAULT_PORT;
    if (plg_streq(m.action, "start_pair")) {
        pair_check(m.host, port);
        return;
    }
    if (m.stale || !m.command[0] || !plg_once(&m)) return;
    if (!plg_streq(m.command, "PowerOn") && !plg_streq(m.command, "Wake")) {
        printf("[-] " ID ": '%s' is not supported (only PowerOn)\n", m.command);
        return;
    }
    if (!m.host[0]) {
        printf("[-] " ID ": '%s' ignored: the device has no IP address\n", m.command);
        return;
    }
    char id[40];
    plg_json_str(buf, "live_id", id, sizeof(id));
    if (!id[0]) {
        if (discover(m.host, port, id, sizeof(id)) != 0) {
            /* a console in Instant-On standby may not answer discovery: it needs its Live ID */
            printf("[-] " ID ": no Live ID set and %s did not answer discovery\n", m.host);
            return;
        }
        printf("[*] " ID ": Live ID %s found on %s\n", id, m.host);
    }
    if (!live_id_ok(id)) {
        printf("[-] " ID ": the Live ID is not valid\n");
        return;
    }
    int r = power_on(m.host, port, id);
    printf("[*] " ID ": power on %s -> %s:%d %s\n", id, m.host, port, r == 0 ? "sent" : "failed");
}

int main(int argc, char **argv) {
    char path[128];
    int fd = plg_open(argc, argv, ID, path, sizeof(path));
    if (fd < 0) return 1;
    s_udp = socket(AF_INET, SOCK_DGRAM, 0);
    if (s_udp < 0) {
        perror("socket AF_INET");
        return 1;
    }
    int one = 1;
    setsockopt(s_udp, SOL_SOCKET, SO_BROADCAST, &one, sizeof(one));
    char buf[4096];
    while (plg_running) {
        int r = plg_recv(fd, buf, sizeof(buf), 1000);
        if (r < 0) break;
        if (r > 0) handle(buf);
    }
    close(fd);
    close(s_udp);
    unlink(path);
    printf("[*] " ID ": stopped\n");
    return 0;
}
