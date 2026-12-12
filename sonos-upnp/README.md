# Sonos (UPnP)

A Sonos speaker over its local UPnP control (HTTP, port 1400): the commands of the Hub's Sonos template, with a volume that works on players that refuse the relative volume call (the Arc answers UPnP error 803).

| Command | Notes |
|---|---|
| `Play`, `Pause`, `Stop`, `NextTrack`, `PreviousTrack` | AVTransport |
| `MuteOn`, `MuteOff`, `Mute` (toggle) | RenderingControl, channel Master |
| `VolumeUp`, `VolumeDown` | GetVolume then SetVolume by `step` (default 2); a held key repeats about 4 times a second |
| `SetVolume` | value 0-100 (API, MQTT payload or a range command) |
| `DefaultVolume` | sets the device's **Default volume** setting (0-100) |
| `Vol5`..`Vol50`, any `Vol<N>` | a fixed volume named in the command, for buttons and activities that cannot send a value |

Volume is read and set on channel `LF` with `Master` as fallback. Config: `host`, `port` (default 1400), `step`. Nothing is written to flash.

Test: `gcc -I <harmony-ng-plugins>/common sonos_upnp.c -o /tmp/su && python3 test_fake_sonos.py /tmp/su /tmp/work`
