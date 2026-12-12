# Harmony-NG plugin: MantelMount MM860 (UDP)

Controls a MantelMount MM860 motorised TV mount from a Harmony Hub running
[HarmonyNG](https://github.com/iranl/harmony-ng). The mount speaks short ASCII
commands over UDP port 81, which the Hub's built-in TCP/HTTP commands can't send.

Commands: `Home`, `M1`..`M9` (recall preset), `Stop`, `JogUp/Down/Left/Right`,
`SaveM1`..`SaveM9` (save the current position). Raw `MMR#`, `MMS#`, `MMJ#` are also accepted.

Protocol source: [midibach/ha-mantelmount-mm860](https://github.com/midibach/ha-mantelmount-mm860),
confirmed with a status query (`MMQ`) against a real mount (firmware 563).

## Build

GitHub Actions builds it on every push to `main`: it runs a native test against a fake
mount, cross compiles with the Bootlin `mips32--uclibc` toolchain, and uploads
`mantelmount-udp.tar.gz` (plus its SHA-256) as a workflow artifact.

## Install on the Hub

1. Download the `mantelmount-udp` artifact from the latest Actions run and unzip it.
2. Hub web UI > Settings > Plugins & Marketplace > Upload Archive (.tar.gz). The Hub needs
   authentication on, because plugins run as root.
3. Devices Setup > Add Device > Plugin, choose "MantelMount MM860 (UDP)", set the mount's
   IP address (and port 81).

## Undo

Plugins page > Installed > remove the plugin, and delete the device that used it.

## Not verified yet

- The `device_type` value in `manifest.json` (`Other`) is a guess; if the Hub rejects the
  manifest, that field is the first thing to change.
- Nothing here has been run on a real Hub yet. Test with `Stop` or a status-neutral preset
  recall with nothing in the mount's way before trusting it with a TV on the wall.
