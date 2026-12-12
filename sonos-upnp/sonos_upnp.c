/* sonos-upnp: a Sonos speaker (tested on an Arc) over its local UPnP control (HTTP, port 1400):
 * the same commands as the Hub's Sonos template, with a volume that works on players that refuse
 * the relative volume call (the Arc answers UPnP error 803).
 *
 *   Play Pause Stop NextTrack PreviousTrack   AVTransport
 *   MuteOn MuteOff Mute (toggle)              RenderingControl
 *   VolumeUp / VolumeDown   a step is GetVolume + SetVolume (config "step", default 2);
 *                           a held key repeats about 4 times a second
 *   SetVolume               value 0..100 (a command with a range: scenes, MQTT, API)
 *   DefaultVolume           sets the volume of the device's default_volume setting
 *   Vol0 .. Vol100          a fixed volume in the name (Vol25): buttons and activities
 *
 * The volume is read and set on channel "LF" (the Arc answers there), with "Master" as fallback.
 * Rules of the Hub (docs/PLUGINS.md in harmony-ng): foreground, one poll() loop, one-shot commands
 * act on tap or press only. Nothing is written to flash. */
#include "plugin.h"

#define ID "sonos-upnp"
#define DEFAULT_PORT 1400
#define DEFAULT_STEP 2
#define REPEAT_MS 250
#define HTTP_MS 1500

static uint64_t s_last_step;

/* One UPnP action of service "RenderingControl" or "AVTransport". inner: the arguments after
 * InstanceID. Returns the HTTP status, -1 without an answer. */
static int soap_svc(const char *host, int port, const char *svc, const char *action, const char *inner,
                    char *resp, size_t sz) {
    char body[800], hdr[256], path[64];
    snprintf(body, sizeof(body),
             "<?xml version=\"1.0\" encoding=\"utf-8\"?><s:Envelope xmlns:s=\"http://schemas.xmlsoap.org/soap/envelope/\" "
             "s:encodingStyle=\"http://schemas.xmlsoap.org/soap/encoding/\"><s:Body>"
             "<u:%s xmlns:u=\"urn:schemas-upnp-org:service:%s:1\"><InstanceID>0</InstanceID>%s</u:%s></s:Body></s:Envelope>",
             action, svc, inner, action);
    snprintf(hdr, sizeof(hdr),
             "Content-Type: text/xml; charset=\"utf-8\"\r\n"
             "SOAPACTION: \"urn:schemas-upnp-org:service:%s:1#%s\"\r\n",
             svc, action);
    snprintf(path, sizeof(path), "/MediaRenderer/%s/Control", svc);
    return plg_http(host, port, "POST", path, hdr, body, resp, sz, HTTP_MS);
}

static int soap(const char *host, int port, const char *action, const char *chan, const char *extra,
                char *resp, size_t sz) {
    char inner[160];
    snprintf(inner, sizeof(inner), "<Channel>%s</Channel>%s", chan, extra);
    return soap_svc(host, port, "RenderingControl", action, inner, resp, sz);
}

/* Transport and mute commands: 1 when handled (done or failed), 0 when not one of them */
static int simple_command(const char *host, int port, const char *cmd) {
    static const struct { const char *name, *action, *args; } av[] = {
        { "Play", "Play", "<Speed>1</Speed>" }, { "Pause", "Pause", "" }, { "Stop", "Stop", "" },
        { "NextTrack", "Next", "" }, { "PreviousTrack", "Previous", "" },
    };
    char resp[1024];
    for (size_t i = 0; i < sizeof(av) / sizeof(av[0]); i++) {
        if (!plg_streq(cmd, av[i].name)) continue;
        int code = soap_svc(host, port, "AVTransport", av[i].action, av[i].args, resp, sizeof(resp));
        printf("[*] " ID ": %s -> %s:%d (HTTP %d)\n", cmd, host, port, code);
        return 1;
    }
    int mute = -1;
    if (plg_streq(cmd, "MuteOn")) mute = 1;
    else if (plg_streq(cmd, "MuteOff")) mute = 0;
    else if (plg_streq(cmd, "Mute")) {
        if (soap(host, port, "GetMute", "Master", "", resp, sizeof(resp)) != 200) {
            printf("[-] " ID ": no mute answer from %s:%d\n", host, port);
            return 1;
        }
        const char *p = strstr(resp, "<CurrentMute>");
        mute = p && p[13] == '1' ? 0 : 1;
    }
    if (mute < 0) return 0;
    char extra[64];
    snprintf(extra, sizeof(extra), "<DesiredMute>%d</DesiredMute>", mute);
    int code = soap(host, port, "SetMute", "Master", extra, resp, sizeof(resp));
    printf("[*] " ID ": mute %d -> %s:%d (HTTP %d)\n", mute, host, port, code);
    return 1;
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
    /* "SetVolume" takes its number from value; "Vol<N>" (Vol25) carries it in its name, for buttons
     * and activities that cannot send a value */
    long target = m.value;
    int named = plg_prefix(m.command, "Vol") && m.command[3];
    for (const char *d = m.command + 3; named && *d; d++)
        if (*d < '0' || *d > '9') named = 0;
    if (named) target = atol(m.command + 3);
    int dflt = plg_streq(m.command, "DefaultVolume");
    if (dflt) {
        /* the device's own default volume setting (0..100); not set: nothing to do */
        target = plg_json_int(buf, "default_volume", -1);
        if (target < 0 || target > 100) {
            printf("[-] " ID ": DefaultVolume ignored: set the device's Default volume (0-100)\n");
            return;
        }
    }
    if (dflt || named || plg_streq(m.command, "SetVolume")) {
        if (!plg_once(&m) || target < 0 || target > 100) return;
        const char *chan = "LF";
        if (get_volume(m.host, port, &chan) < 0) {
            printf("[-] " ID ": no volume answer from %s:%d\n", m.host, port);
            return;
        }
        set_volume(m.host, port, chan, (int)target);
        return;
    }
    if (!plg_once(&m)) return;
    if (!simple_command(m.host, port, m.command)) printf("[-] " ID ": unknown command '%s'\n", m.command);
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
