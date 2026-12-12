/* sonos-volume: volume up/down and "set volume" for a Sonos speaker (tested on an Arc), over
 * its local UPnP control (HTTP, port 1400).
 *
 * Some Sonos players (the Arc) refuse the relative volume call (UPnP error 803) but accept an
 * absolute SetVolume. So a step reads the volume and sets it again: GetVolume + SetVolume.
 * The speaker answers on the channel "LF" (some also on "Master"): LF is tried first.
 *
 *   VolumeUp / VolumeDown   step (config "step", default 2); a held key repeats about 4 times a second
 *   SetVolume               value 0..100 (a command with a range: scenes and activities)
 *
 * Rules of the Hub (docs/PLUGINS.md in harmony-ng): foreground, one poll() loop, one-shot commands
 * act on tap or press only. Nothing is written to flash. */
#include "plugin.h"

#define ID "sonos-volume"
#define DEFAULT_PORT 1400
#define DEFAULT_STEP 2
#define REPEAT_MS 250
#define HTTP_MS 1500

static uint64_t s_last_step;

/* One RenderingControl action. Returns the HTTP status, -1 without an answer. */
static int soap(const char *host, int port, const char *action, const char *chan, const char *extra,
                char *resp, size_t sz) {
    char body[640], hdr[256];
    snprintf(body, sizeof(body),
             "<?xml version=\"1.0\" encoding=\"utf-8\"?><s:Envelope xmlns:s=\"http://schemas.xmlsoap.org/soap/envelope/\" "
             "s:encodingStyle=\"http://schemas.xmlsoap.org/soap/encoding/\"><s:Body>"
             "<u:%s xmlns:u=\"urn:schemas-upnp-org:service:RenderingControl:1\"><InstanceID>0</InstanceID>"
             "<Channel>%s</Channel>%s</u:%s></s:Body></s:Envelope>",
             action, chan, extra, action);
    snprintf(hdr, sizeof(hdr),
             "Content-Type: text/xml; charset=\"utf-8\"\r\n"
             "SOAPACTION: \"urn:schemas-upnp-org:service:RenderingControl:1#%s\"\r\n",
             action);
    return plg_http(host, port, "POST", "/MediaRenderer/RenderingControl/Control", hdr, body, resp, sz, HTTP_MS);
}

/* The current volume 0..100, -1 when the speaker does not say. *chan: the channel that answered. */
static int get_volume(const char *host, int port, const char **chan) {
    static const char *const chans[] = { "LF", "Master" };
    char resp[1024];
    for (int i = 0; i < 2; i++) {
        if (soap(host, port, "GetVolume", chans[i], "", resp, sizeof(resp)) != 200) continue;
        const char *p = strstr(resp, "<CurrentVolume>");
        if (!p) continue;
        int v = atoi(p + 15);
        if (v < 0) v = 0;
        if (v > 100) v = 100;
        *chan = chans[i];
        return v;
    }
    return -1;
}

static int set_volume(const char *host, int port, const char *chan, int v) {
    char extra[64], resp[512];
    if (v < 0) v = 0;
    if (v > 100) v = 100;
    snprintf(extra, sizeof(extra), "<DesiredVolume>%d</DesiredVolume>", v);
    int code = soap(host, port, "SetVolume", chan, extra, resp, sizeof(resp));
    if (code != 200) {
        printf("[-] " ID ": SetVolume %d on %s:%d failed (HTTP %d)\n", v, host, port, code);
        return -1;
    }
    printf("[*] " ID ": volume %d -> %s:%d\n", v, host, port);
    return 0;
}

static void step(const char *host, int port, int delta) {
    const char *chan = "LF";
    int v = get_volume(host, port, &chan);
    if (v < 0) {
        printf("[-] " ID ": no volume answer from %s:%d\n", host, port);
        return;
    }
    int n = v + delta;
    if (n < 0) n = 0;
    if (n > 100) n = 100;
    if (n != v) set_volume(host, port, chan, n);
}

static void handle(const char *buf) {
    plg_msg_t m;
    plg_parse(buf, &m);
    if (m.stale || !m.command[0] || m.is_release) return;
    if (!m.host[0]) {
        printf("[-] " ID ": '%s' ignored: the device has no IP address\n", m.command);
        return;
    }
    int port = (int)plg_json_int(buf, "port", DEFAULT_PORT);
    if (port < 1 || port > 65535) port = DEFAULT_PORT;
    int st = (int)plg_json_int(buf, "step", DEFAULT_STEP);
    if (st < 1 || st > 20) st = DEFAULT_STEP;

    int dir = plg_streq(m.command, "VolumeUp") ? 1 : plg_streq(m.command, "VolumeDown") ? -1 : 0;
    if (dir) {
        /* press and tap step at once; a repeat steps again at most every REPEAT_MS */
        uint64_t now = plg_mono_ms();
        if (m.is_repeat && now - s_last_step < REPEAT_MS) return;
        s_last_step = now;
        step(m.host, port, dir * st);
        return;
    }
    if (plg_streq(m.command, "SetVolume")) {
        if (!plg_once(&m) || m.value < 0 || m.value > 100) return;
        const char *chan = "LF";
        if (get_volume(m.host, port, &chan) < 0) {
            printf("[-] " ID ": no volume answer from %s:%d\n", m.host, port);
            return;
        }
        set_volume(m.host, port, chan, (int)m.value);
        return;
    }
    printf("[-] " ID ": unknown command '%s'\n", m.command);
}

int main(int argc, char **argv) {
    char path[128];
    int fd = plg_open(argc, argv, ID, path, sizeof(path));
    if (fd < 0) return 1;
    char buf[4096];
    while (plg_running) {
        int r = plg_recv(fd, buf, sizeof(buf), 1000);
        if (r < 0) break;
        if (r > 0) handle(buf);
    }
    close(fd);
    unlink(path);
    printf("[*] " ID ": stopped\n");
    return 0;
}
