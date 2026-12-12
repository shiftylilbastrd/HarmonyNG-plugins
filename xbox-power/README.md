# Xbox Power On

Turns on an Xbox One or Series X|S over the local network. The console listens on UDP port 5050 for a small SmartGlass "power on" packet that holds its Live Device ID; it needs no sign-in. The console must be in **Instant-On** power mode.

| Command | Notes |
|---|---|
| `PowerOn` (also `Wake`) | sends the packet to the console and to the broadcast address, twice |

- Config: `host` (console IP), `live_id`, `port` (default 5050). With no `live_id` the plugin asks the console for it (discovery) before waking it; the **Find Xbox** button does the same and fills the field in.
- Power off is not supported: it needs the authenticated SmartGlass protocol or Microsoft's cloud.
- Packet format as in OpenXbox/xbox-smartglass-core-python (MIT). Nothing is written to flash.

Test: `gcc -I <harmony-ng-plugins>/common xbox_power.c -o /tmp/xb && python3 test_fake_xbox.py /tmp/xb /tmp/work`
