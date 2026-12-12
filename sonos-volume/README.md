# Sonos Volume

Volume up/down and set-volume for Sonos players that refuse the relative volume call (the Arc answers UPnP error 803). A step reads the volume (GetVolume) and sets it again (SetVolume), on the `LF` channel with `Master` as fallback.

| Command | Notes |
|---|---|
| `VolumeUp`, `VolumeDown` | one step (config `step`, default 2); a held key repeats about 4 times a second |
| `SetVolume` | value 0-100, for scenes and activities |

Config: `host`, `port` (default 1400), `step`. Mute, play and pause can come from the Hub's Sonos template. Nothing is written to flash.

Test: `gcc -I <harmony-ng-plugins>/common sonos_volume.c -o /tmp/sv && python3 test_fake_sonos.py /tmp/sv /tmp/work`
