---
name: tv-testing
description: "Use when running anything on a rooted test TV (ssh c5, or ssh webos-tv): installing a rebuilt plugin, boot script, kernel module or app build; playing DTS/DTS-HD/TrueHD audio; checking eARC, the route log or the kernel module; driving the DTS Enabler app; or verifying a change on-device before a release."
---

# Testing on the TV

Two TVs, both on webOS 10.3.1, firmware 33.31.68, kernel 5.4.268-329.ptl4tv.5, rooted
(Homebrew Channel). Use the one this machine reaches:

| | Owner's C5 | Contributor's C2 |
|---|---|---|
| Model | OLED77C51LA | OLED42C27LA |
| Host | `ssh c5` | `ssh webos-tv` (192.168.178.31) |
| Sound | TV speakers, **no receiver** | Samsung soundbar on eARC |
| Can test | decoding, the app, the boot script, loading the module | also DTS/TrueHD to a receiver |

**Never play a DTS or TrueHD bitstream on the C5:** on TV speakers it is loud noise. Test the
decoder there with [silent-decoder.sh](silent-decoder.sh).

The rest of this file was written on the C2. On the C5 use `c5` for `webos-tv`.

## Access

- The C5 needs its key's passphrase. If `ssh -o BatchMode=yes c5 true` asks for it, ask the user.
- `luna-send` over SSH prints nothing without a terminal:
  `ssh -tt c5 'unset LD_PRELOAD; luna-send -n 1 ...'`.
- Before touching anything, check that nothing is playing:
  `ps w | grep -c "[p]ipeline_process"` must print 0.
- `ssh webos-tv` (root, key auth; host 192.168.178.31). Use `-o BatchMode=yes`.
  Busybox userland: `ps -ef`, `scp -O` (legacy protocol).
- If it stops answering, the TV is in standby or rebooting: ping, wait, and ask the
  user to turn it on. After a reboot `/tmp` and `/run/dts25` are empty.

## Install a build

| What | Where on the TV |
|---|---|
| `restore/out/libgstdtsdec.so` | copy to `/run/dts25/home/dts25/libgstdtsdec.so.new`, then `mv` it over `libgstdtsdec.so`. It is found through the registry, not bind-mounted, and a process can have the old one mapped. Keep a copy to put back |
| `restore/init_dts25.sh` | `/run/dts25/home/dts25/init_dts25.sh` (the boot hook `/var/lib/webosbrew/init.d/restore_dts25` runs it) |
| `kmod-out/*.ko`, `kmod/earc-route-load.sh` | `/run/dts25/home/dts25/hdmi/` |
| app `index.html`, `css/`, every changed `js/*.js` | `/media/developer/apps/usr/palm/applications/io.github.josippapez.dtsenabler/` |
| app `service/service.js`, `report-server.js`, `get-clip.js`, every changed `lib/*.js` | `/media/developer/apps/usr/palm/services/io.github.josippapez.dtsenabler.service/`, then `pkill -f io.github.josippapez.dtsenabler.service` |

Copy with `scp -O FILE webos-tv:/tmp/x`, or `ssh HOST 'cat > /tmp/x' < FILE`, then
`cat /tmp/x > TARGET`. Whole-product install is `sh install.sh` from
the CLI tarball, or a release through Homebrew Channel and Enable:

```sh
ssh -tt c5 'unset LD_PRELOAD; luna-send -i luna://org.webosbrew.hbchannel.service/install "{\"ipkUrl\":\"<release .ipk url>\",\"ipkHash\":\"<sha256>\"}"'   # ends with finished:true
ssh -tt c5 'unset LD_PRELOAD; luna-send -n 1 -w 250000 luna://io.github.josippapez.dtsenabler.service/enable "{}"'
ssh -tt c5 'unset LD_PRELOAD; luna-send -n 1 -w 270000 luna://io.github.josippapez.dtsenabler.service/test "{}"'
```

## Test the decoder without sound

`silent-decoder.sh OLD.so NEW.so` runs both builds in a private mount namespace with faked
opt-ins and sound output and a silent sink. It prints what each case sends (S16LE 2 channels is
a bitstream, S32LE is decoded) and the md5 of the decoded samples. It changes nothing on the TV.
It cannot show HD or TrueHD reaching a receiver. It plays the app's test clips, which the TV
downloads: press **Run self-test** in the app once before the first run.

```sh
ssh c5 'cat > /tmp/silent-decoder.sh' < .claude/skills/tv-testing/silent-decoder.sh
ssh c5 'cat > /tmp/new.so' < webos25/restore/out/libgstdtsdec.so
ssh c5 'cp /run/dts25/home/dts25/libgstdtsdec.so /tmp/old.so; unshare -m sh /tmp/silent-decoder.sh /tmp/old.so /tmp/new.so; rm -f /tmp/old.so /tmp/new.so /tmp/silent-decoder.sh'
```

## Boot script modes

`sh /run/dts25/home/dts25/init_dts25.sh` with: `W25_PT=start|stop` (passthrough
watcher and the earc_route holder), `W25_APPDTS=on|off`, `W25_CHECK=1` (report only),
`W25_STAND_DOWN=1`. Flags in `/run/dts25/home/dts25/`: `passthrough`, `passthrough-hd`, `decode-dts`.
Run modes with `</dev/null`, detached ones with `setsid`.

## Play audio (C2 only)

1. Tunnel the app's inspector: `ssh -N -L 19998:127.0.0.1:9998 webos-tv` (async).
   Kill a stale one first: `lsof -nP -iTCP:19998 -sTCP:LISTEN`.
2. Launch the app: `luna-send -n 1 luna://com.webos.applicationManager/launch '{"id":"io.github.josippapez.dtsenabler"}'`.
3. Click a sample with [cdp.py](cdp.py) (needs `websocket-client`):
   `python3 cdp.py 'document.getElementById("btnPlayTs").click()'`.
   Buttons: `btnPlayTs` (DTS-HD MA 5.1 .ts), `btnPlayTrueHd`. The first press downloads the clip,
   so wait for it to start. Read UI state the same way
   (`document.getElementById("tileSoundSum").textContent`). After replacing `index.html`, run
   `location.reload(true)`.

## Check the result

- Never read `lstatus` or `dot_module_connection` under `/proc/aaudio` while something plays,
  nor a module's `prop` or `module/*/status`. All but the graph send the audio DSP a print
  command, which has crashed a C5's DSP; the graph can deadlock the sound driver. Either way the
  TV can have no sound until a restart.
- Route log: `/run/dts25/lgroute.log` (truncate with `: >` before a play). HD working:
  `earc_route holds LG's bypass` then `eARC unmixed, carrier passes`.
- eARC: `grep -E 'OutputCodec|EArcOnOff' /proc/lgtv-driver/audio/sndout`;
  `Pass-Through` = bypass, `PCM`/codec name = mixed.
- Module: `lsmod | grep earc`, `/sys/module/earc_route/parameters/*`
  (`app_overrides`, `overrides`), `dmesg | grep earc_route:`, loader output
  `/run/dts25/hdmi-watch.out`, unit `systemctl status dts25-earc`.
- Sound output: `/run/dts25/sound-output` (`<pid> external_arc passThrough`). HD needs
  Digital Sound Output on Pass Through.
- Boot script log: `/tmp/dts25.log`. App log: `installed/log/dtsenabler.log` in the app's folder,
  with the raw shell output in `/tmp/dtsenabler.log`.

## Rules

- Verify every rebuilt binary here before committing it (`.claude/rules/releasing.md`).
- Test the negative path too (module unloaded, HD off) and leave the TV as found. C2: HD on,
  module loaded, stock backups untouched. C5: passthrough as it was, HD off, the installed
  decoder back.
- Never `rmmod earc_route` while a stream plays; stop it through `W25_PT=stop`.
