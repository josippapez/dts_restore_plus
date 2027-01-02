# eARC route kernel module (webOS 25 and 26, C1 and CX)

`earc_route-<generation>.ko` lets a DTS or TrueHD bitstream from an app, or DTS from an
HDMI input, reach an eARC receiver, and DTS core from an HDMI input also reach one on
optical or ARC. On webOS 25 and 26 one load opens LG's DTS check,
accepts DTS-HD in `_cb_output_status`, and overrides `_set_output` to LG's bypass for an
HDMI DTS stream or an app holding the `/dev/earc_route` lease.

Four builds ship, from one source tree:

| Build | Kernel | TVs |
|---|---|---|
| `earc_route-5.4.ko` | 5.4.268 | webOS 25 on 33.22.x and 33.31.x |
| `earc_route-6.12.ko` | 6.12.44 | webOS 26 on 43.21.x and 43.22.x |
| `earc_route-4.4.ko` | 4.4.84-229 | C1 (webOS 6) |
| `earc_route-4.4-cx.ko` | 4.4.84-219 | CX (webOS 5, 04.64.00) |

The two 4.4 builds hook another LG driver in another way: see
[Kernel 4.4](#kernel-44-webos-6). The rest of this page is about 5.4 and 6.12 unless it
says otherwise.

The loader passes each LG function's address and size from `/proc/kallsyms`, and
the module derives every data address and struct offset from LG's own code when
it loads. If anything does not match, it refuses to load.

It has two modes. The audit (`mode=0`) derives and prints everything, then unloads: it
probes, hooks and patches nothing. The session (`mode=7`, `--dts-hd`) is a port of
[lg-g5-dts](https://github.com/dakenf/lg-g5-dts)'s `tools/dts-hd-route`
(GPL-2.0-only) onto our derived addresses. It changes the running kernel, and every
change is listed with its undo under
[Kernel writes and their undo](#kernel-writes-and-their-undo). It
handles either HDMI audio decoder, 0 or 1, and keeps an HDMI input on DTS by itself
(see [HDMI input](#hdmi-input-mode7)).

In the audit, a missing HDMI symbol or unmatched pattern is only reported as "not
available". The session needs them all and refuses without them.

## Contents

- **Overview**: what the module does, [status](#status), [files](#files)
- **Safety**: [kernel writes and their undo](#kernel-writes-and-their-undo)
- **Using it**: [Load (on the TV, as root)](#load-on-the-tv-as-root), [In the app](#in-the-app)
- **Design**: [What is derived](#what-is-derived-and-from-where), [HDMI derivation](#hdmi-derivation), [The session load](#the-session-load-mode7), [HDMI input](#hdmi-input-mode7), [Kernel 4.4](#kernel-44-webos-6)
- **Building and testing**: [Build](#build), [Test](#test), [Adding a kernel](#adding-a-kernel)

## Status

Experimental. It has run on these kernels:

| Kernel | TVs |
|---|---|
| 5.4.268-329.ptl4tv.5 (33.31.x) | C2, C3, CS, C5, G5 |
| 6.12.44-352 (43.21.x, 43.22.x) | C3, C4, G2, G3, G5 |
| 4.4.84-229.kcl4tv.6 | C1, see [Kernel 4.4](#kernel-44-webos-6) |
| 4.4.84-219.jcl4tvmr.6 | one CX, see [Kernel 4.4](#kernel-44-webos-6) |

On any other webOS 25 or 26 kernel the app loads it only after a second press on
**DTS-HD and TrueHD**. The receivers it was heard on are in
[Send DTS to a receiver](../README.md#send-dts-to-a-receiver-passthrough-opt-in).

**Not run on a TV that we know of:**

- kernel 5.4.268-329.ptl4tv.2 (33.22.x), host-tested only;
- DTS from an HDMI input on decoder 0, host-tested only. App playback has held LG's bypass
  on decoder 0. A TV on its own speakers can't confirm it: `_set_output` never matches there
  (`mask=0x2` without `optical`). Every `pass match`, `pass nomatch` and `hd`
  line prints the decoder.

DTS from an HDMI input has run on decoder 1: PS5 DTS on a C2, and a set-top box on a CS
(OLED55CS6LA, 33.31.68), where a Samsung HW-Q930F showed DTS, DTS-HD and DTS:X. The CS run
used a script to write the HDMI input's DSP properties, which the module now does itself.
On a C5 (33.31.68) set to optical, DTS core from a Google TV Streamer matched and LG's status
event was accepted as DTS. No receiver was connected.

## Files

| File | What it is |
|---|---|
| `core/` | Shared by every target: `module.h` (struct module, parameters, modinfo), `lease.h` (`/dev/earc_route`), and for BRK targets `hook.h`, `code.h` (functions by name, accepted by link-independent shape) and `core.h` (hook table, patching) |
| `platform/` | Per kernel ABI: `linux-5.4-6.12.h` (kprobes), `linux-4.4.h` (raw BRK hooks, C1 and CX) |
| `target/aud-hal/` | webOS 25 and 26 (LG aud_hal): `earc_route.c` (audit `mode=0`, session `mode=7`), `earc_decode.h`, `earc_hdmi.h`, `earc_probe.h` (derivations and decisions, shared with the test) |
| `target/legacy-audio/` | LG's old AUDIO_* driver (C1, W21K; 4.4.84-229), no built-in addresses, built through `earc_route_brk.c`; experimental, ships behind the app's 4.4 DTS-HD opt-in (see [Kernel 4.4](#kernel-44-webos-6)) |
| `target/legacy-audio-cx/` | The same hooks at the CX's offsets (04.64.00, 4.4.84-219), built as `earc_route-4.4-cx.ko`; loaded only with Full-rate DTS-HD on, run on one CX |
| `build.sh`, `build.py` | Container build of every generation plus ABI, import and export checks against kernel captures |
| `earc-route-load.sh` | TV-side loader (root, busybox sh + python3, or python 2.7 on 4.4) |
| `test/run.sh` | Runs every suite below |
| `test/captures/` | `fetch.sh` and `kernels.tsv`: private kernel captures (git-ignored), one directory each |
| `test/aud-hal/` | Host test: sha-keyed oracles, refusal tests, C5/G5 and 5.4/6.12 differences |
| `test/legacy-audio/` | Shape check and derivation on the host, then the 4.4 module on every 4.4 capture in QEMU |
| `test/loader/` | `earc-route-load.sh`'s kernel check with stand-in modules (`run.sh`), and on each capture (`captures.sh`) |

## Safety

### Kernel writes and their undo

This list must stay complete: a change that adds a write adds its row here.

**5.4 and 6.12** (`target/aud-hal/earc_route.c`), in the order the session makes them. The
audit makes none.

| Write | Made by | Undo |
|---|---|---|
| break-hook list: our BRK #4 and #6 nodes, only when the kernel has not registered its own | `register_kernel_break_hook` | `unregister_kernel_break_hook`, #6 then #4 |
| kprobe on the module's own self-test leaf, twice | `register_kprobe` | `unregister_kprobe`, before the next step |
| kprobe on `aimc_set_property`'s entry | `register_kprobe` | `unregister_kprobe` |
| kprobe on the `cmp w0,#1` in `alsa_decoder_start` | `register_kprobe` | `unregister_kprobe` |
| kprobe on the `_cb_output_status` name load (*) | `register_kprobe`, before the gate is opened | `unregister_kprobe`, after the gate is restored |
| the DTS check (the gate), word 0: `mov w0,#0` -> `mov w0,#1` (*) | `aarch64_insn_patch_text` under `cpus_read_lock` | the same call writes `mov w0,#0` back, but only if the live word is still the one we wrote |
| kprobe on the `_cb_output_status` compare (*) | `register_kprobe`, after the gate is opened | `unregister_kprobe`, before the gate is restored |
| kprobe on `_set_output`'s entry | `register_kprobe` | `unregister_kprobe` |
| kernel thread `earc-dts-window` | `kthread_create_on_node`, `wake_up_process` | `kthread_stop` |
| the `/dev/earc_route` device | `misc_register` | `misc_deregister` |
| kprobe on `sndout_earc_output_type`'s entry | `register_kprobe` | `unregister_kprobe` |
| kprobe on `sndout_mute_input`'s entry | `register_kprobe` | `unregister_kprobe` |
| a subscription to the DSP event `hdmi_dts_format_changed`, one per HDMI decoder, once the start probe has acted for it | `aimc_register_named_event`, from the kernel thread | `aimc_unregister_named_event` |

(*) Left out on a kernel that already has the change: see
[The session load](#the-session-load-mode7).

While they are in place, the probes and the thread also change this:

| Change | Made by | Undo |
|---|---|---|
| registers of the probed call: codec and bypass of `_set_output`, the start compare, the property value, the status compare and the name load | that site's probe | none needed: they last for that one call |
| the mix word of LG's eARC output request, set to 0 while an app holds the lease | the `sndout_earc_output_type` probe | none needed: it is that one request, and LG's next one passes unchanged once the lease is closed |
| the mute word of LG's input-mute request, set to 0 for the matched DTS decoder | the `sndout_mute_input` probe | none needed: it is that one request |
| LG's own state for an HDMI input on DTS, through LG's own functions: `sndout_mute_input` (unmute), `input_set_hdmi`, `aimc_set_property` (`start` 0, then 1), `input_drop_data(0)` | the kernel thread (unmute) and the format-change event (the rest) | none: the input stays started and unmuted until LG sets it again |

`passthrough_cleanup` undoes a session. It runs on every failed load and in
`cleanup_module`, in this order: mute probe, start probe, kernel thread, device,
subscriptions, property probe, mix probe, `_set_output` probe, status compare probe, DTS
check, name probe, break hooks. The module cannot be unloaded while an app holds the lease.

**4.4** (`core/core.h`, `platform/linux-4.4.h`, `target/legacy-audio*/target.h`). This build
has no exit, because 4.4 calls break hooks outside RCU: most of it stays until the TV
restarts. The hook sites are under [Kernel 4.4](#kernel-44-webos-6).

| Write | Made by | Undo |
|---|---|---|
| the `/dev/earc_route` device | `misc_register` | restart. `misc_deregister` only when the load fails with no site patched |
| break-hook list: one node | `register_break_hook` | restart. `unregister_break_hook` only when the load fails with no site patched |
| three hook sites: one instruction each becomes a `brk` | `aarch64_insn_patch_text` under `get_online_cpus` | restart. `enabled` set to 0 leaves LG's behaviour unchanged |
| three HBR hook sites, on a CX five, while an `es_*` parameter is not 0 | the same | all three `es_*` set to 0 write LG's instructions back |
| C1 only: six HDMI hook sites and the thread `earc_hdmi`, while `hdmi` is not 0 | the same, and `kthread_create_on_node` | `hdmi` set to 0 stops the thread and writes LG's instructions back |
| C1 only: three optical hook sites, while `hdmi_optical` is 1 | the same | `hdmi_optical` set to 0 writes LG's instructions back |
| the resume slots in the module's own text | the same | restart |
| while an app holds the lease: registers and stack values of the hooked calls, and the mix word of LG's eARC output request | the hooks | none needed: they last for that one call |
| while an app holds the lease and `es_out` is set: LG's `gArcOutModeFormat` | the `_AUDIO_ConnectOutput_FindOutModule` hook | LG rewrites it at its next output connect |
| C1 only, while `hdmi` is not 0 and DTS comes in: the audio type LG reads for that input, its eARC output word and transmitter format | the HDMI hooks and the `sndout_earc_output_type` hook | none needed: they last for that one call |
| C1 only, while `hdmi_optical` is 1 and DTS comes in: the encoded type LG connects optical with | the `_spdif_connect_output` hook | LG's next connect, when it opens a decoder for what follows |
| C1 only, the same: how LG's decoder has the DSP hand the input on, packed as for AC-3, and the format it notes (10, as LG's PCM branch) | the `_AUDIO_SetDecoderParam_Input` hook | LG sets each decoder up when it opens it. For PCM the input reads as "no audio" until the old one is closed |
| C1 only, when DTS from HDMI starts: LG's ALSA control "Sndout EARC Outputtype" | the thread, through `/dev/snd/controlC0` | LG's service writes it again for the next format |
| C1 only, during DTS-HD from HDMI: commands to LG's DSP modules HDMI_IN_0 and INCTRL_10 or INCTRL_11 | the thread, through `/proc/aaudio` | LG sets both up again for the next format |
| CX only, while an app holds the lease: LG's PCM output word becomes `2,5,0,0,0` | the `sndout_earc_output_type` hook | closing the lease passes the kept word to LG's handler |

## Using it

### Load (on the TV, as root)

```sh
sh earc-route-load.sh                 # audit: decode, print to dmesg, unload
sh earc-route-load.sh --dts-hd        # the session, until rmmod earc_route
sh earc-route-load.sh --check         # every loader check and the build choice, no insmod
```

On 4.4 there is no audit, and `--dts-hd` loads the module until the TV restarts.

`--dts-hd` refuses, before `insmod`, if another DTS tool is loaded
(`dts_gate`, `dts_core_route`, `gh_dts_native`) or `/var/lib/lg-dts-core/enabled`
exists; the audit only reports those.

Read-only parameters report the state:

- **What is in place:** `mode`, `gate_open`, `gate_opened_by_us`, `hooks_registered` (0 where the
  kernel has its own break hooks), `selftest_passed`, `probe_registered` (`_set_output`),
  `hd_probes_registered` (2, or 0 where LG's kernel needs neither), `input_probes_registered`
  (2), `mute_registered`.
- **Who holds the lease:** `app_route`.
- **Counters:** `calls_seen`, `calls_matched`, `overrides`, `app_overrides`, `hd_status_seen`,
  `hd_status_accepts`, `hd_name_seen`, `hd_name_fixes`, `input_starts`, `input_properties`,
  `format_changes`, `mix_clears`, `mute_fixes`.

`/dev/earc_route` is the app lease: an app opens it and writes its renderer
index plus 1 (`1` or `2`) once. While that file is open, `_set_output` for that
renderer on eARC is forced to LG's bypass; the kernel drops the lease when the
file is closed, by the app or by its crash or kill. The latest writer holds it: an older
holder's close leaves the newer lease alone. The module cannot be unloaded while the file
is open. Its handler table
is laid out from the kernel's own calls (`misc_open`, `__fput`, and
`__vfs_write` on 5.4 or `vfs_write` on 6.12), and the module refuses to load
when they do not match.

In dmesg, the session prints `earc_route: pass nomatch ...` for the first 8 `_set_output` calls that miss the policy, with every input of the decision: `index`, `desc` (0 = null descriptor, `mask` then shown as 0), `mask`, that decoder's `adec<index>-codec`/`open`/`started` (`no-adec-slot` for an index above 1, which has no ADEC slot), and the call's `codec-arg`/`bypass-arg`.

The `.ko` files sit next to the script. There is
no release allowlist: the loader reads the running kernel's own modules under
`/lib/modules/$(uname -r)` and `/usr/lib/modules/$(uname -r)` (sorted, until
eight with an init have been read) and loads the one `earc_route-*.ko` whose
vermagic and `struct module` layout (`.gnu.linkonce.this_module` size,
`init_module`/`cleanup_module` offsets) equal theirs. A stock module without an
init or exit (the C1's `atsc_dtv_soc_chip.ko` has neither) has no offset for it
and only counts for the rest. The builds are:

| module | vermagic | size/init/exit |
|---|---|---|
| `earc_route-5.4.ko` | `5.4.268 SMP preempt mod_unload aarch64` | 0x380/0x150/0x338 |
| `earc_route-6.12.ko` | `6.12.44 SMP preempt mod_unload aarch64` | 0x4c0/0x138/0x480 |
| `earc_route-4.4.ko`, `earc_route-4.4-cx.ko` | `4.4.84 SMP preempt mod_unload aarch64` | 0x300/0x158/0x2d8 |

The two 4.4 builds have the same vermagic and layout, so `init_4.4.sh` puts only the one
for the running kernel next to the loader.

The loader refuses, before `insmod`, unless:

- `/sys/module/module/parameters/sig_enforce` is not `Y`: our builds are
  unsigned, and a kernel that enforces signatures (the C6 on 43.11.71, 43.21.79 and 43.22.38,
  the G6 on 43.22.54 and 43.99.98, the B6 on 43.22.31) rejects them with "Key was rejected by service". The C6 kernel
  is built with `CONFIG_MODULE_SIG_FORCE=y`, trusts only LG's built-in key, and runs
  LG's EKP hypervisor (`/proc/ekp/enabled` is 2), so signing can't be turned off;
- the kernel has stock modules, at least one has an init, and they all agree on
  layout and on vermagic. Vermagics may differ only in the release's local version: a
  CX on 04.64.00 has `demod_khal.ko` at `4.4.84-219.jcl4tvmr.6 SMP ...` beside modules at
  `4.4.84 SMP ...`;
- exactly one `earc_route-*.ko` has that layout and one of those vermagics exactly;
- every needed symbol is in `/proc/kallsyms` exactly once, in the core kernel,
  with type T/t (`_etext`: T/t/D/d) and a non-zero address.

The module then derives every LG address and offset from the kernel's code and
refuses itself on any mismatch. What neither checks: `struct kprobe`'s size and
`flags` offset are compiled per generation, measured on 5.4.268-329 and
6.12.44-352; a kernel of the same vermagic with a different kprobe layout is not
detected. The session's own kprobe self-tests run before it changes anything. `test/loader/run.sh` tests these rules with generated
stand-in modules.

A missing HDMI symbol is not passed: the audit reports it, and the session refuses.
Before loading, the loader prints one
`earc-route: other-tool:` line for each other DTS tool it sees, without
refusing: `/var/lib/lg-dts-core` (and whether its `enabled` file exists),
Glasshouse's `/var/lib/lg-dts-native`, and loaded modules `dts_gate`,
`dts_core_route` and `gh_dts_native`.

It then runs `insmod` once and prints one result line. The module re-checks
every address against `[_stext, _etext)`, compares `fn_mutex_lock` and
`fn_mutex_unlock` with the symbols the kernel resolved for it, and refuses a
derived data address that is misaligned or not within 64 MiB after `_etext`.

### In the app

DTS Enabler loads the module through a systemd oneshot (`dts25-earc.service`) while
**DTS-HD and TrueHD** is on. Turning that off, Turn off and Remove unload it, and a busy
unload is reported. On a C1 it loads with **DTS-HD**, on a CX only with
**Full-rate DTS-HD**, and on both it stays until the TV restarts.

**DTS from HDMI devices** needs the module too and keeps it loaded while DTS-HD is off. The
boot script sets `optical` for it: see
[`../README.md`](../README.md#dts-from-hdmi-devices-opt-in). The C1's switch of that name is another one:
it needs DTS-HD on and sets `hdmi` ([Kernel 4.4](#kernel-44-webos-6)).

## Design

### What is derived, and from where

Each analysed function is decoded whole, from its kallsyms address to the next
symbol. A dataflow pass tracks what every register holds. Each value below must
come from one exact pattern; anything else refuses.

| Value | Derived from |
|---|---|
| NONPCM, HAL_A | `audio_hal_earc_set_output_format`: the only static word argument 0 is stored to; HAL_A is that store's base register |
| rate, HAL_B | same function: the only static word argument 1 is stored to; HAL_B is that store's base |
| CS0, CS2 | NONPCM-12 and NONPCM-4, only if that function accesses both words through the HAL_A base; CS2 also has to be the word `audio_hal_earc_set_mute` sets or clears bit 18 in |
| mode select | a word that function loads from HAL_A+0 |
| channel count | `audio_hal_earc_set_channel`: the only static word argument 0 is stored to; must be HAL_B |
| acmod | same function: argument 1's word, through the HAL_B base. The function must also read the rate and NONPCM words |
| control | `audio_hal_earc_set_audio_mode`: the word stored as `(word & ~7) \| mode` through HAL_B |
| block-manager mutex | `bm_connect_block` and `bm_disconnect_block`: the one static mutex they lock and unlock around their `_locked` call, arguments passed through. Both must use the same mutex |
| clock table, stride, entry 3 | `aud_clock_update_output`: the mutex is table + index * stride + offset (the stride from the index scaling: `3 * idx << 5` on 5.4, `ubfiz`/`sub`/`lsl` = `idx * 0x70` on 6.12). The table is where the one pair of byte loads at entry+8/+9 followed by an 8-byte load at entry+16 starts; the mutex offset (0x38 on 5.4, 0x48 on 6.12) must be an aligned 32-byte field after +0x18 inside the entry. Also requires the index <= 3 check |
| clock object fields | same function: the object at entry+16; its rate is the one word argument 1 is stored to (+12 on 5.4, +8 on 6.12); if argument 2 is also stored as a word (+12 on 6.12) the function takes a channel count and the flag is argument 3, else argument 2; the flag is the one byte store (+16 on both). The control at object+128; the callback is the one load from it that is called with argument 1 as its argument 0 (+32 on 5.4, +40 on 6.12), and with a channel count also one distinct load called with argument 2 (+48 on 6.12) |

Struct offsets the route uses are checked the same way. The connection walk
(+48 list, +16 peer, +32 owner, +40 port id, +88 block-info) is checked in
`_bm_disconnect_block_locked`, through its `_bm_get_block_port(_bm_find_block_by_block_info(info), port, 1)`
call. `bm_get_block_info_by_index` must return +88. The renderer's +76/+77 are
checked in `renderer_get_pcm_bypass` and `renderer_get_uid_pcm_bypass_head`. The
output's +44 == 3, +76 rate, +84 and +129 eARC-on are checked in `output_set_earc_on`;
when the clock function takes a channel count, that function must also pass it
output+72. Its calls also confirm `fn_aud_clock_update_output` and `fn_audio_hal_earc_set_on`.
`aud_hal_set_arc_channel`, which the 6.12 clock function calls, is a stub
(`mov w0, #0; ret`) on every 6.12 kernel measured.

Still fixed in the source, because no code pattern carries them: LG's semantic
constants (output and clock index 3, port 0x100, the 0x50020020 HD command and
its format block, HAL mode values 6/7 and the CS0 bits). Also the renderer's
+44/+48/+52 and the output's +68/+72/+80 fields, which are read but not
derivable from the analysed functions. `aimc_send_command` and
`aud_hal_set_arc_sample_rate` are trusted from kallsyms alone. The callback is
only compared, so a wrong value refuses the route.

### HDMI derivation

`earc_hdmi.h` derives what the session needs beyond the table above. The audit prints it on
`earc_route: hdmi` lines. `_cb_output_status` goes through the engine above.
`_set_output` (larger than `ED_MAX_INSNS`), the ADEC table (its index is a value
loaded from a control struct, which the engine's argument-scaled value cannot
hold) and the break-hook functions go through a small tracker that is sound per
basic block: it forgets every register at each branch target, and declines a
function with an indirect branch or a branch that leaves it. Each value below
comes from one exact pattern; none, or two candidates, is "not available".

The loader passes the HDMI functions like the others. One rule validates them
(`earc_hdmi_valid`, used by the module and the test): aligned, inside
`[_stext, _etext)`, and for analysed ones a non-zero multiple-of-4 size that
does not pass `_etext` and is at most 16 KiB.

| Value | Derived from |
|---|---|
| DTS gate and its state | `aud_hal_dts_supported`'s two words: stock (`mov w0,#0; ret`), switched (`mov w0,#1; ret`: another tool is active), a breakpoint (another tool is probing it), or unknown |
| `_set_output` kprobe site, mask offset | its first word (a kprobe can sit on it; any `brk` there is reported as another tool's probe), and the offset of the only 32-bit load from a copy of argument 1 whose loaded register is compared with an immediate (0x14). That 0x20 in that word means eARC is fixed in the source |
| ADEC table base, stride, codec/open/started | `alsa_decoder_codec`: `slot = constant + index * stride` from `sbfiz x,xI,#1,#32; add x,x,wI,sxtw; add xS,<constant>,x,lsl #5` (stride 96), the index being the value `cmp wI,#1; b.hi` checked in the same block (`b.gt`, signed, on 5.4.268-329.ptl4tv.2: it too accepts indexes 0 and 1 and rejects every index above them); codec is the only 32-bit store through the slot, open the only byte offset loaded through it. `alsa_decoder_start` must form the same base and stride and load exactly two slot bytes, open and started. ADEC 0 = base, ADEC 1 = base + stride |
| `_cb_output_status` DTS-HD sites | the event codec is the word loaded from argument 0. Exactly one compare of it with an immediate is the acceptance: shape 1 (5.4) `cmp codec,#4; b.ls` to the 32-bit store of the codec, shape 2 (6.12) the last compare of the chain `cmp #2; b.eq; b.ls; cmp #3; b.eq; cmp #4; b.ne`, whose `b.ne` falls through into that store. The store is the supported branch; the one `ldr x,[constant, codec, lsl #3]` is the name load and gives the table. The output register (x19 on every kernel measured) is the base register of that store, taken only if the engine shows it holding argument 2 at the compare |
| break-hook list head, hook fields | `register_kernel_break_hook`: its only pre-indexed 64-bit load from a constant base. `call_break_hook`, which must compute the same head: its one `blr`, the one `ldr xN,[xN]` (the node), the one 64-bit load from the node into the `blr` register (`fn`, +16), and, of the node's two 16-bit loads, the one `cmp x, w, uxth` compares (immediate, +24) and the other (mask, +26) |
| kprobe handlers, service symbols | by name: `kprobe_breakpoint_handler`, `kprobe_breakpoint_ss_handler`, `kretprobe_breakpoint_handler` (6.12 only), `aarch64_insn_patch_text`, `cpus_read_{lock,unlock}`, `[un]register_kprobe`, `[un]register_kernel_break_hook`. In the kernels' ksymtab: `[un]register_kprobe`, `cpus_read_{lock,unlock}`; not exported: the patch function and the break-hook pair |
| non-PCM word, physical | `struct earc_layout.nonpcm` minus `_stext & ~0xfffff`: the image is loaded at physical 0 plus its text offset (`/proc/iomem` on the C5: `00088000-0197ffff : Kernel code`) |

Any `brk #4` (what a kprobe plants) inside `_cb_output_status` is reported with
its offset as another tool's probe, before the pattern is judged; `brk #0x800`
(`BUG()`) is not.

Live reads, all through derived addresses inside the 64 MiB after `_etext`,
nothing written: ADEC 0's and ADEC 1's codec, open and started; the name table's entries and
strings; and the break-hook list. That walk starts at the head and reads, for at
most 32 nodes, only `next`, `fn` and the word after `fn`, and only from nodes
inside the kernel image: those are static objects that are never freed, and
removing a node rewrites one `next` pointer, so no RCU is needed. It stops at
the first node outside the image (another module's) without reading it. It
prints each image node and whether the walk was complete and met the kprobe
handlers, which is how the audit says whether they are registered. The stock
hook objects are not derived: `arch_init_kprobes`, which names them, is init
text and is freed after boot.

lg-g5-dts (G5 33.30.80) reads the non-PCM word at physical 0x264d5bc; on G5
33.31.x it is 0x264d5c4. Its ADEC 1 addresses are 8 below ours as well: the
data moved by 8 between those firmwares, it is the same word.

### The session load (`mode=7`)

A port of lg-g5-dts's DTS-from-HDMI path onto the addresses our decoders derive,
so it needs no per-TV constants. lg-g5-dts is pinned to one G5 image; its
conflict rule, self-test, DTS-core policy and gate patch are reused, its
hardcoded addresses replaced by the derived set and the audit's break-hook walk.
`earc_probe.h` holds the pure decisions (shared with the test); `earc_route.c`
holds the kernel ABI and the live calls. The load first runs the same HDMI
derivation the audit runs and **refuses** (never degrades) unless every item it
depends on derived cleanly, the DTS check is stock or already returns 1 (see
below), no probe-relevant site holds a breakpoint, and `_set_output`'s entry is
kprobe-placeable (`earc_mode_refusal`). It also needs `earc_hd_refusal`: the
`_cb_output_status` sites derived with no breakpoint in the function, the ADEC
table, the output register, no SP/ZR in the probed instructions, both
kprobe-placeable, and a live name table with more entries than the bound.

**Kernels that already have the change.** Some stock kernels ship what the
session would patch or probe in. It then leaves that as it is, instead of
refusing:

| Stock kernel | DTS check | `_cb_output_status` | Gate patch | Both status probes |
|---|---|---|---|---|
| C2/CS/G2, C5, G5 (5.4 and 6.12) | `mov w0,#0` | `cmp wC,#4`, 6 names | yes | yes |
| 2026 OLED (`W26O` 43.11.81, 43.21.98) | `mov w0,#1` | `cmp wC,#4`, 6 names | no | yes |
| C3/G3 (`W23O` 33.31.68), G4 (`W24O` 23.23.30) | `mov w0,#1` | `cmp wC,#9`, 11 names | no | no |

Everything else in [Kernel writes and their undo](#kernel-writes-and-their-undo) is placed
on every kernel.

A check that already returns 1 is neither patched nor restored (`gate_open=1`,
`gate_opened_by_us=0`); mode 7 re-reads it before arming and refuses if it no
longer returns 1. The words are the same as another tool's patch would leave,
so this relies on the loader refusing beside the known DTS modules. A compare
of 7 or more with codec 7 named inside the table needs neither status probe
(`hd_probes_registered=0`): LG's code accepts and names codec 7 itself.
A G3 on 43.22.04 runs the session with the gate patch and both probes left out. The 2026
OLEDs in the second row are host-tested only: the C6, G6 and B6 refuse unsigned modules
(see [Load](#load-on-the-tv-as-root)).

**DTS-HD.** lg-g5-dts has two modules built from one source:
`tools/dts-core-route` (the `_set_output` probe, ADEC codec 48) and
`tools/dts-hd-route`, which is the same file with the policy codec changed to 51
and two more kprobes in `_cb_output_status` (`status_hooks.h`). Its DTS-core
sessions never have those two; its DTS-HD session loads `dts_gate.ko`, then the
HD module with all three probes. The two modules apply the same override
(`regs[2] = 0`, `regs[3] = 1`) and differ on the `_set_output` path only in the
policy codec, so one load has the gate, the two status probes and the
`_set_output` override on ADEC codec 48 or 51. It serves a DTS core session as
well as a DTS-HD one: a core session then runs with the name probe in place, and
a core-to-HD track change never passes through an open gate without it. The
compare probe still acts only for event codec 7 while an ADEC slot is started on
codec 51 (which slot: *Decoder 0 and decoder 1* below).

LG's output-status event for DTS-HD carries codec 7. `_cb_output_status` only
runs past its entry for output types 2 and 3 (optical and eARC; any other type
returns -1 before the compare), accepts codecs up to the bound (4), turns
anything else into codec 0 (PCM signalling), and on both paths loads the codec's
log name from a 6-entry table, so codec 7 already reads past that table in
stock code once the gate lets a DTS-HD stream start. The two probes:

- *compare* (`hd-compare`, `cmp wC,#4`): for event codec 7 on an output of type
  3 while the ADEC slot it reads is started on codec 51, continue at the supported branch
  (`hd-supported`, the `str wC,[xOutput,#68]`) with the codec register untouched
  and the compare skipped, as its `b.ls` (5.4) or the fall-through of its `b.ne`
  (6.12) would. Unlike lg-g5-dts, which leaves the flags of an earlier compare,
  the flags are set to those of an accepting compare (Z and C).
- *name load* (`name-load`, `ldr xN,[table,xI,lsl #3]`): for an index outside
  the table, put the table's own last entry in `xN` and skip the load. The
  table size is the live count the audit prints (`entries=6`), not a constant,
  and the substitute is read once at load from `table[entries-1]`, an entry the
  count has already checked as a pointer to a string in the kernel's data
  (`"???"` on all 13 saved kernels of both generations). lg-g5-dts substitutes
  its own strings (`dts-hd`, `unknown`); those would be module memory, which
  LG's log call reads after the pre-handler has returned, so a task preempted
  there across an unload would read freed memory. The `dts-hd` label in LG's
  log is given up for that.

Both are needed because accepting codec 7 is what sends it to the name load on
the supported path. The open gate is what lets a codec-7 event reach the name
load at all, so the name probe is registered before the gate is
opened and removed after it is restored. Every override lasts until
`rmmod earc_route`; the app lease lasts while its `/dev/earc_route` is open.

**Decoder 0 and decoder 1.** These TVs have two HDMI audio decoders: `adec.p0`,
with the DSP instance `dsp0/hdmi0`, and `adec.p1`, with `dsp0/hdmi1`. On a C5 an
HDMI input keeps the decoder it used last, so a source can play on either one.
lg-g5-dts overrides decoder 1 only.

`_set_output`'s first argument is the main-audio decoder. `_connect_output` and
`_connect_output_all` compute it with `common_input_convert_index`: ADEC port N
(0 to 3) stays N, and AMIXER port N becomes N + 4. In its bypass branch the
function connects renderer `index` to the mixer (`bm_connect_block_reserved_out`)
and calls `decoder_set_output_mode(index, 1, 1)`. That function takes only 0 or
1 and indexes the same ADEC table, so for 0 and 1 the ADEC slot, the renderer and
the decoder are one number. The kernel builds the compressed path the same way
for both decoders: `input_set_type`, `decoder_preconnect`,
`renderer_preconnect` and `renderer_create_bypass_pipeline` check no index. The
bypass gain belongs to mixer 0 and serves both decoders. What has run on a TV is under
[Status](#status).

- *Policy*: index 0 or 1, read through that decoder's slot.
  `earc_adec_slot` gives the slot of index 0 or 1 and nothing for any other
  index, so a mixer input (4 to 12) never reads past the two derived slots.
  The mask, codec, open and started conditions are unchanged.
- *Matched decoder:* each policy match records its index (an atomic word). The
  DTS-HD acceptance then reads only that decoder's slot. Before the first
  match, either slot started on codec 51 accepts. Nothing guarantees that the first match comes before a
  status event. After a match the other slot is ignored, because a decoder can
  stay open on an earlier input. `_cb_output_status`'s DTS-HD path itself reads
  no ADEC state; the ADEC condition comes from lg-g5-dts. The name-load probe
  does not depend on the decoder.
- *Prints:* `pass match index=N ... adecN-codec=`, `pass nomatch index=N ...
  adecN-codec= open= started=` (`no-adec-slot` for an index above 1),
  `hd status ... matched=M adec0-codec= started= adec1-codec= started=
  decoder=D: ...` and `hd name ... matched=M`, where M is the recorded decoder
  (-1 before a match) and D the decoder accepted for (-1 for stock).

**Stage a (break handlers + self-test).** On both generations a plain pre-handler
kprobe needs the BRK #4 (trap) and #6 (single-step) handlers; the BRK-based
single-step is upstream's on both (v5.4.268 `arch_prepare_ss_slot` ends the
slot with `BRK64_OPCODE_KPROBES_SS`), not an LG change. It never reaches
the kretprobe trampoline (#7, 6.12 only), so that hook is not registered. The
module walks the kernel's break-hook list: if both handlers are already on it, it
does nothing; if the walk is incomplete, or a node would also answer #4 or #6
(`(want & ~node_mask) == node_imm`), or the immediate/mask were not derived, it
refuses; otherwise it registers module-owned hooks (mask 0) pointing at the
kernel's own handlers, through `register_kernel_break_hook`'s kallsyms address.
The self-test then probes a leaf (`add w0,w0,#1`), whose pre-handler sets x0 to 10
and expects 11 with exactly one hit; `register_kprobe` on a core-text function of
the still-initialising module succeeds (the module is `MODULE_STATE_COMING`,
`try_module_get` succeeds, the function is not in the init section). The leaf stays a named symbol: on 6.12 `register_kprobe`
returns `-ENOENT` unless kallsyms resolves the probed address. The session
then runs lg-g5-dts's second pass on the same leaf, since their probes redirect
`pc`: the pre-handler sets x0 to 10, adds 4 to `pc` and returns 1, and the call
must come back as 10 with one hit (the leaf is first checked to be exactly
`add w0,w0,#1; ret`). `kprobe_breakpoint_handler` of every capture resumes at
`regs->pc` without single-stepping when the pre-handler returns non-zero.

Stage a is needed because, on 5.4, LG's `init_kprobes` begins with a vendor test
of a flag that only a `kprobe` kernel command-line parameter sets and returns
before registering anything (verified in three 5.4 captures; the live C5's command
line has no such parameter), so every 5.4 TV lacks the two break hooks while
`register_kprobe` itself works. On 6.12 `init_kprobes` runs ungated and the kernel
registers the #4, #6 and #7 hooks, so stage a finds them already present (`already`), as
seen on a G3 (43.22.04) and a G5 (43.21.96).

**Kernel functions.** `register_kernel_break_hook`, `unregister_kernel_break_hook` and
`aarch64_insn_patch_text` are not exported. The session calls them, `misc_register`,
`misc_deregister` and LG's own functions through their kallsyms addresses. Everything else
is a normal import, listed under [Build](#build).

**Hand-declared kernel structs** (`earc_route.c`, with static assertions). `struct
pt_regs` (`regs[31]` at +0, `pc` +256, `pstate` +264: the `user_pt_regs` prefix;
`kprobe_breakpoint_handler` of every capture reads `[regs,#256]` and
`[regs,#264]`; the probes touch x2/x3, the derived registers, `pc` and the NZCV
bits of `pstate`) and `struct break_hook` (`fn` +16,
`imm` +24, `mask` +26, 32 bytes) are identical on both generations. `struct
kprobe` differs: `addr` +0x28, `pre_handler` +0x40 on both; its size is 0x88 on
5.4 (flags +0x80) and 0x80 on 6.12 (flags +0x78, after `fault_handler` was
dropped). The kernel touches nothing past `flags`, so that is the full size; we
zero the struct and set only `addr` and `pre_handler`. The sizes are
`-D` macros from `build.py`; the `_Static_assert`s, compiled per generation, are
the layout check (the captures hold no kprobe instance to measure directly).

**6.12.** `aarch64_insn_patch_text` has the same signature
(`int(void **addrs, u32 *insns, int cnt)`), the pre-handler contract is the same
(non-zero skips single-stepping), the break-hook layout and
the registration/patch call conventions match 5.4. Nothing refuses on 6.12 for a
generation reason. Only `struct kprobe`'s size differs, and that is handled.
The probes work on both shapes of `_cb_output_status` by the same rule
(continue at the derived supported branch): on 5.4 that is the `b.ls` target, on
6.12 the instruction after the `b.ne`. The host test derives the sites and the
registers (codec w6, output x19, name x7 from index x4, 6 entries) on all five
6.12 oracle kernels.

The pre-handler runs in breakpoint context: it calls no kernel function but `printk` (first 5 matches, first 8 non-matches), takes no
lock, sleeps not, reads only the load-time bounds-checked ADEC addresses and the
caller's descriptor (null-checked), updates atomics, and rewrites x2/x3 for a match. The two `_cb_output_status` pre-handlers obey the
same contract: they read the probed instruction's own registers, the output's
type word through the output pointer the function itself has just read through
(null-checked), and both ADEC slots' codec and started flags; they print the first 8
stock and first 5 acting hits each (`earc_route: hd status codec=... `,
`earc_route: hd name codec=...`), and write `pc`, the NZCV flags and
the name register. The name written there is a pointer into the kernel image
(the table's last entry), because LG's log call uses it after the pre-handler
has returned. The start, property, mix and mute pre-handlers also take no
lock, never sleep and call nothing but `printk`; the last two write one word of the
request LG passed in. No pre-handler is probed or
calls a probed function, so no probe recursion is possible; a `NOKPROBE_SYMBOL` marker,
which lg-g5-dts uses, is unnecessary here and unavailable freestanding.

### HDMI input (`mode=7`)

On C2/CS, C5 and G5, LG's `input_set_hdmi` sends every DTS type to the HDMI
input's DSP instance as `codec=0` (PCM), and `alsa_decoder_start` then skips
`input_start` and `input_drop_data(0)` for a DTS ADEC codec, so the instance stays
dropped. C3/G3's kernel handles DTS there itself. Mode 7 makes the others do the same:

| Probe | Site | Acts when | Does |
|---|---|---|---|
| start | the `cmp w0,#1` after `bl input_get_hdmi_codec` in `alsa_decoder_start` | that decoder's ADEC slot is open on 48 or 51 and the input reads PCM | `w0 = 0`: LG starts the input and clears its drop |
| property | `aimc_set_property` entry | called from `input_set_hdmi` with `codec=%d` 0 or `mode=%d` 1, not forced PCM, for the input of a decoder open on 48 or 51 | sends C3/G3's values: type 4 codec 5 / mode 1, 202 codec 6 / mode 4, 203 codec 5 or 6 (by rate) / mode 5; the 1000+ types modes 6, 7, 8 |
| format change | the DSP's `hdmi_dts_format_changed` event, subscribed per decoder after the start probe acted | a DTS sub-type change (the DSP drops the input) | under LG's decoder lock: `input_set_hdmi`, `start` 0 then 1, `input_drop_data(0)`, as C3/G3's `input_hdmi_dts_format_changed_cb` |

Derived from LG's code: the start compare and its index register, the input
table and the decoder lock (`alsa_decoder_start`), `input_set_hdmi`'s frame, its
audio-info offset (`add x1,sp,#K` before `GetAudioInfo`), its input and forced-PCM
registers and format strings (read back at load), and the input's uid offset
(`input_drop_data`). LG's input-mute request layout is also derived: mode 7
clears stale mute for the matched DTS decoder and reapplies LG's native mute
setter after bypass routing, without changing output mute. Counter: `mute_fixes`.

**Verified:** host-tested on C5 5.4, G3 5.4 and C5 6.12, with mutation refusals. On
a C2 (33.31.68), PS5 DTS surround survives PCM-to-DTS transitions and TV
mute/unmute. The removed userspace bypass unmute had left this path muted.
**Not verified:** the format-change path and live HDMI DTS on other profiles.

**Optical.** LG's mask is 0x2 for optical, for optical with the TV's speakers and for the
speakers alone, so it can't show that the speakers are off. The parameter `optical` (0 by
default, writable) says so instead: the boot script sets it to 1 only while the sound output
is `external_optical` on Pass Through. While it is 1, `_set_output` with mask 0x2 matches a
decoder open and started on DTS core (48), never DTS-HD, and the status event 5 of that
decoder is accepted for output type 2. ARC has eARC's mask and type and needs no parameter.
The rule follows mihir-io's LG-C5-DTS-Passthrough (see [`NOTICE`](NOTICE)).

### Kernel 4.4 (webOS 6)

`earc_route-4.4.ko` acts only while a process holds the `/dev/earc_route` lease
(renderer index plus 1, as above) and `enabled` is 1. The app takes it only with
**Full-rate DTS-HD** on, for DTS-HD and TrueHD inside LG's DD+ passthrough (`dtsddp`,
`truehdddp`). An 8-channel PCM carrier, as on webOS 25, was silent on a C1 and crashed
audio DSP0, so no 4.4 TV uses it. The load arms these hooks:

| Hook | Does |
|---|---|
| `AUDIO_SetIecOutEncodedType` | eARC on, leased renderer is LG's main audio: encoded type MAT (6) |
| `sndout_earc_output_type` | leased renderer is LG's main audio: clears LG's eARC mix flag |
| `_AUDIO_SetSRCFormat+0x6c` | leased renderer: keeps its converter at 192 kHz, 8 channels, 16 bit |

**HBR (off by default).** LG sets eARC up as 2 channels for an app's ES renderer; TrueHD
(as MAT) and full-rate DTS-HD MA or DTS:X need 8 channels at 192 kHz. HBR is configured while
`es_out`, `es_ch` or `es_rate` is not 0, and only then are these hooks armed:

| Hook | Does |
|---|---|
| `sndout_connect_output+0x94` | takes LG's own bypass branch for the leased renderer's ES device, whatever LG's main audio is |
| `_AUDIO_ConnectOutput_FindOutCtrlModule+0x22c` | `es_rate` instead of LG's 48 kHz default |
| `_AUDIO_ConnectOutput_FindOutModule+0xc4` | `es_out` (1: ES) and `es_ch` instead of LG's PCM and 2 channels |

With HBR the encoded type follows any lease, not only the main audio's. The first
non-zero `es_*` checks `_AUDIO_ConnectOutput_FindOutModule`, which the load does not
need, and is refused (`ENODEV`) on code that is not the analysed one; setting all three
back to 0 restores LG's code at the three sites. Set them after the load: as load
parameters they are refused (`EBUSY`). A change applies from LG's next eARC connect, which
a starting stream makes.

```sh
cd /sys/module/earc_route/parameters
echo 8 > es_ch; echo 192000 > es_rate; echo 1 > es_out   # the tested configuration
echo 0 > es_ch; echo 0 > es_rate; echo 0 > es_out        # off
```

Read-only: `lease` (holder), `hits` (hook calls), `overrides`, `mix_clears`,
`src_fixes`. The module has no exit: it stays loaded until the next reboot.

Status: the author of the HBR hooks ran them, armed unconditionally, on a C1 (03.53.45)
with an LG soundbar and a Sony STR-DN1080: DTS-HD MA, DTS:X and TrueHD Atmos lock, played
by apps that write to LG's ES renderer. This build, with its hooks armed only by `es_*`,
then ran on a C1 (OLED65C1PTB, webOS 6.5.3, 4.4.84-229.kcl4tv.6) with an LG S95QR on eARC,
set to the tested configuration above, with Native Jelly 0.12.0 sending TrueHD as MAT and
DTS-HD as IEC 61937 inside LG's DD+ passthrough:

| Track | Soundbar | During play |
|---|---|---|
| TrueHD Atmos 7.1 (48/24) | Dolby Atmos | `Pass-Through`, `Mix_option=0` |
| DTS-HD MA 5.1 (48/24) and 7.1 (48/16) | clean (labelled E-ARC) | `Pass-Through`, `Mix_option=0` |
| DTS-HD MA + DTS:X 7.1 (48/24) | clean (labelled E-ARC) | `Pass-Through`, `Mix_option=0` |
| DTS-HD High Resolution 7.1, 96 kHz | clean (labelled E-ARC) | played to its end |

`lease` went back to 0 after each stop, `mix_clears` stayed 1 and `src_fixes` 0, and no
burst was dropped. A 96/24 Master Audio track was not tried.

With the app's **Full-rate DTS-HD** switch (app 2.92.2), HBR ran on an OLED77C1PUB (03.53.45)
with a Denon: the receiver showed DTS-HD MSTR on over a dozen DTS-HD MA films, and the route
log counted no bad, dropped or lost frames. 96/24 Master Audio tracks played fine too.
An OLED55C1RLA on firmware 03.41.05 (webOS 6.4.0, kernel built Nov 20 2024) played DTS-HD MA
and DTS:X at full rate over eARC to a soundbar, switching from and back to AC-3 included (#72).
An OLED65C11LB on 03.40.87 (webOS 6.4.0) sent DTS-HD MA, DTS:X, TrueHD and Atmos to a Denon at full rate (#142).
On an OLED65C14LB (03.53.45) a Pioneer SC-LX59, which has no eARC and gets its sound over HDMI from an eARC
extractor, showed DTS, DTS-ES Discrete, DTS-HD Master Audio for MA 5.1 and 7.1, Dolby TrueHD at 48 and
96 kHz, Dolby Atmos over TrueHD, and Dolby Digital Plus, with test clips in LG's own player.

**HDMI input (off by default, C1 only).** LG's HDMI receiver on webOS 6 recognises DTS, but its
audio service has no route for it. While the parameter `hdmi` names an input (1 to 4), and only
then, these hooks are armed (`target/legacy-audio/hdmi.h`):

| Hook | Does |
|---|---|
| `decoder_hdmi_audiomode_get+0x40` | LG's service polls an input's type here: DTS-HD (202 at 192 kHz) reads as raw HBR (0x3f8), LG's TrueHD passthrough, and DTS (4 at 48 kHz) as PCM. Right after PCM, and when eARC goes on or off, both read as "no audio" for 450 ms, or the service keeps its decoder open |
| `decoder_config+0x638` | the same type for the decoder LG sets up; one for another format ends the route. LG's PCM decoder, which DTS gets, does not pass here |
| `sndout_earc_output_type` | with no lease held: LG's eARC word becomes `2,6,..,0` (as for TrueHD) or `2,2,..,0` for DTS |
| `MIXED_IP_AUDIO_SetEarcOutputFormat` | with no lease held: eARC is labelled compressed for DTS |
| `aud_log_default` | reads the lines the audio DSP logs by itself, for `earc: underflow` and `earc: feed`. Changes nothing |
| `HDMI21_HAL_Rx_Check_CSDIrq+0x160`, `HDMI21_HAL_Rx_Get_AudioType+0xa4` | the receiver's interrupt and LG's 30 ms poll, each just after reading the format detectors: a false format change reads as the format before it (below) |

The stream's bytes are not read or changed. The hook changes the eARC word only when something
writes it, and LG's service does not always do so when DTS starts: a film with DTS-HD MA then stayed
silent, with the word at PCM. So a thread, `earc_hdmi`, writes it for each start, as `amixer` would:
the "Sndout EARC Outputtype" control, under ALSA's lock. It also gives LG's own word back when PCM follows
or the TV plays something else: LG's service took DTS for PCM, so it sees no change and writes nothing.
"No audio" alone does not do that, or each pause would restart eARC. For DTS-HD the thread also starts what LG leaves
stopped. It writes to the `cmd` files of two DSP modules under `/proc/aaudio`: to HDMI_IN_0 the
data-drop flag (`0x43040008 1 0x100`), then to INCTRL_1x rate, unmute and start (`0x52040004
192000`, `0x53030004 0`, `0x10010000`). INCTRL_11 feeds the output from LG's decoder 1, INCTRL_10
from decoder 0, and `_gMainAudioIndex` says which one plays: 0 when the TV comes back to this input
from another HDMI input. It sends them 150 ms after a stream starts or LG sets up a decoder for it, and
once more 250 ms later if the DSP has not logged `earc: feed` by then.

The thread never reads the modules' `status` files: each read makes the DSP print, and LG's driver waits
for that without a limit. The DSP says by itself when its eARC output stays empty: it logs `earc:
underflow` every 2 seconds. At the second such line within 3 seconds, with no `earc: feed` in between, the
thread sends the commands again, and then with each further line. A player that reopens its output after a
long pause causes that.

DTS is routed only while the sound of that input goes to eARC: `_gSndOutEarcOnOff` is set, and LG's
main audio decoder is connected to the input. LG keeps the connected input in `decoder_info[]`
(`decoder_connect` stores it, `decoder_disconnect` clears it). For an app it disconnects only after it
has written the app's eARC word, but closes the decoder at once, so the decoder must be open too. The
eARC hooks read all of this at every call, so an app or another input gets LG's own word. With the
receiver off or the sound on the TV speakers, LG gets its own DTS types: as PCM, DTS would be noise.
On a C1 no noise was heard when the sound moved to the TV speakers, or the receiver was turned off,
during DTS and DTS-HD.

An app's lease wins over HDMI. `hdmi` set to 0 stops the thread and restores LG's code at the
sites of its own. An unknown build refuses `hdmi` (`ENODEV`) and keeps the rest.

**HDMI input to optical (off by default, C1 only, not heard on a TV yet).** With `hdmi_optical` at
1, plain DTS from the `hdmi` input also goes to a receiver on optical (`target/legacy-audio/optical.h`).
DTS-HD has no room there and stays LG's. LG's service takes the DTS for PCM, as on eARC, and its driver would
then mix it and mark it as PCM, which is noise. Three more hooks stop that, armed only while the parameter is 1:

| Hook | Does |
|---|---|
| `_spdif_connect_output+0x88` | LG connects optical: for the DTS from HDMI the encoded type becomes 5, LG's bypass, which sends the input's raw data marked as compressed. LG uses it for AC-3 on Pass Through |
| `_AUDIO_SetDecoderParam_Input+0x210` | LG sets up the HDMI input of its PCM decoder: for the DTS it takes the branch for AC-3, which has the DSP pack the input's data (below). LG's decoder stays a PCM decoder |
| `sndout_spdif_output_type+0x34` | LG's handler of "Sndout Spdif OutputType" connects its outputs only when the type changes. A write by the thread, known by a mark in the upper half of the value, counts as a change and changes no type |

**The first test on a TV was silent.** On an OLED55C14LB (03.53.45) with a Sony receiver, the module without
the `_AUDIO_SetDecoderParam_Input` hook connected optical to the raw data (`hdmi_optical_out` 75) and the
receiver showed no DTS. LG's DSP firmware says why (read in 03.53.45, not measured):

- The DSP module HDMI_IN_0 hands the input on in the mode LG's driver picks from the decoder's codec. In mode 0,
  for PCM, the raw data is 32-bit samples. In mode 1, for AC-3, it is packed: 16-bit words, whatever is in them.
- The optical output reads raw data as 16-bit words and marks it as compressed. Given 32-bit samples it sends each
  one as two words, so the receiver gets `0000 72F8 0000 1F4E` in place of DTS's `F872 4E1F` and finds nothing.
- eARC doesn't have this problem. There LG's driver sends a PCM decoder's raw data as 32-bit samples, and the module only
  changes the label.

A decoder keeps its mode while it is open, and LG took the DTS for PCM, so it would keep the decoder when PCM
follows, or when the sound moves between eARC and optical. So the input reads as "no audio" first: for 450 ms, and
for PCM until LG has closed the decoder, whose packed data would be noise in LG's mixer.

LG connects its outputs when it starts a decoder. If optical doesn't play the raw data 150 ms after DTS starts, the
thread asks for one more connect, up to three times. If that, or a decoder that packs, is still missing then, DTS
is left to LG until the TV leaves the input. A pause alone does nothing.

DTS goes to optical only while LG has the optical output connected and the TV's speakers not, and its output
type isn't PCM. The module reads that in LG's list of connected outputs at each poll and each connect. It can't
see Auto, so whoever sets `hdmi_optical` has to: `init_4.4.sh` sets 1 only while LG says exactly
`external_optical passThrough`. With eARC on, `hdmi_optical` changes nothing.

| Parameter | |
|---|---|
| `hdmi_optical` | 0, off, is the default. Another build refuses it alone (`ENODEV`) and keeps `hdmi` |
| `hdmi_optical_out` | read-only: LG's last connect of optical, its output type times 10 plus the encoded type it got. 75 is Pass Through with the raw data, 70 with PCM |
| `hdmi_optical_to` | read-only: what optical plays. 0 nothing, 1 LG's mixer, 2 the raw data |
| `hdmi_optical_again` | read-only: connects the thread asked for |
| `hdmi_optical_packs` | read-only: LG's decoders the hook had set up to pack DTS |
| `hdmi_optical_ms` | read-only: how long optical played packed DTS |
| `hdmi_optical_fed`, `hdmi_optical_blocked` | read-only: LG's service polls the input every 50 ms. During packed DTS, polls with LG's driver letting the data through to the output, and polls with it blocked: a few at each start |
| `hdmi_optical_empty` | read-only: `spdif: underflow` lines of the DSP during DTS, at most one every 2 seconds: the output had nothing to send |

The last five count from the module's load, so a report made after the film still has them, and the kernel log gets
them each time DTS on optical stops. If the receiver stays silent, they say where to look: `packs` 0, LG set its
decoder up some other way. `blocked` growing, LG's driver keeps the output's data back. `empty` growing, nothing
reaches the output. With `ms` and `fed` growing and `empty` not, data does go out, and its content or its label is wrong.

Read-only: `hdmi_route` (0 none, 1 DTS-HD, 2 DTS), `hdmi_commands` (DSP commands sent),
`hdmi_restarts` (times they were sent again for an empty output, also during a long pause). `overrides` counts the changed words and formats.

A source sends DTS only if the input's EDID lists it, and on webOS 6 LG leaves the receiver's DTS
formats out of that list. `libedidhdmi.so` (`../restore/src/edidhdmi.c`), preloaded into `eim`, adds
them for the input that `hdmi` names, and only to the list LG copies from an eARC receiver on Pass
Through. If LG's 256-byte EDID has no room for both DTS and DTS-HD, it lists DTS alone, or nothing. While
`hdmi_optical` is 1 it adds DTS alone, to whichever list with AC-3 LG gives that input.
After a restart of `eim`, restart `extinput-integration` too: it hands `eim` the receiver's list only
when it starts, and every input keeps LG's basic list until then. The app's experimental switch **DTS from
HDMI devices** sets `hdmi`, loads the library and restarts both services
([how](../app/README.md#dts-from-hdmi-devices-on-a-c1-or-g1-opt-in)). It is offered only on the 03.53.45
kernel, the one the tests run on. No TV has run that switch yet.

Status: on one C1 (03.53.45, HDMI 1, one eARC receiver) Kodi's DTS, DTS-HD MA and DTS:X play with
no LG file patched: films, pauses up to 90 seconds and jumps, and a change to and from TrueHD and DD+.
In that session a script wrote the eARC word instead of the thread. The thread's write was then checked on the same
TV with DTS:X clips and no script: 12 and 59 ms after LG opened its decoder. LG's own write came
1.5 seconds later. The receiver runs firmware its owner changed to decode DTS. HDMI 2 to 4 and other
receivers were not tried. The tests in QEMU run on the 03.53.45 kernel.

**False format changes.** LG's HDMI receiver takes any `F872 4E1F` in the samples for the start of
an IEC 61937 burst, and the next word for its format. LG's driver believes one such reading, mutes
and checks the input again for 0.75 seconds: a dropout in DTS, Dolby or PCM. With `hdmi_hold_ms` set,
`target/legacy-audio/hold.h` stops that on the input `hdmi` names; the others are left alone:

- The channel status says "not PCM": a new format is passed on only once it has lasted `hdmi_hold_ms`.
- It says PCM: only a format word as real streams have it is passed on, 56 of the 65536 values. Some
  sources may send DTS or Dolby without setting the channel status. LG finds those by that word, and still does.

Real starts and stops change the channel status, which samples cannot, and pass at once. The cost: a real
change between two formats with no PCM in between comes 150 ms later, and until then LG goes by the old one.
The app's switch **Prevent short dropouts** sets 150.

Streams marked as PCM were tried on one C1 (03.53.45) with test clips from Kodi, and the switch made no
difference: AC-3 went to the receiver as AC-3, and DTS as PCM, which is noise. LG does that by itself.

| Parameter | |
|---|---|
| `hdmi_hold_ms` | 0, off, is the default |
| `hdmi_holds`, `hdmi_pcm_holds` | read-only: changes held, and those held in PCM |
| `hdmi_hold_passed` | read-only: changes that lasted longer and were passed on |

**CX.** `earc_route-4.4-cx.ko` is the same module for a CX (04.64.00, 4.4.84-219.jcl4tvmr.6):
same vermagic and module ABI as the C1's. Its hooks sit at `_AUDIO_SetSRCFormat+0x64` (device at renderer+0x1a8),
`sndout_connect_output+0xa0`, `FindOutCtrlModule+0x27c` and `FindOutModule+0xb8`. The CX's
`FindOutCtrlModule` connects nothing for a renderer without decoder info; the DD+ carrier
always has one. A CX loads it only once Full-rate DTS-HD is on.

On the CX the `sndout_earc_output_type` hook also holds LG's PCM word. LG's `audiooutputd`
(`libumi`'s `setEArcOutputType`) writes "Sndout EARC Outputtype" again, without comparing, at
every audio or video info message of the player and every eARC status of the receiver. It
takes the codec from the selected track, and the player reports a DTS or TrueHD track as
`pcm`, so in Pass Through the word is `2,1,0,0,mix`. LG's handler reconnects eARC whenever
the word changes, and liblxa connects no ES renderer while it is PCM. `dtsddp` writes
`2,5,0,0,0` back at most three times per stream. While the leased renderer is LG's main
audio, the hook turns a PCM word (`st` 2, `ct` 1) into `2,5,0,0,0`, which LG's handler
ignores as unchanged, and keeps the last one (`word_holds` counts them); any other word
except `2,5,0,0,0` passes and replaces the kept one. When the lease's file is closed, the
module calls LG's handler with the kept word, so what plays next gets the word LG asked for.

A receiver changes mode each time eARC stops and starts. For a player's track (decoder input 10)
LG's `sndout_connect_output` connects nothing, and liblxa connects the ES renderer itself. The hook
at `sndout_connect_output+0xa0` skips that check. So under a plain lease each LG call of it (a new
output word, main audio, sound output) starts eARC again, with the main audio or with whichever ES
renderer is open, the last track's included. A holder that writes `1q` or `2q` to
`/dev/earc_route` with HBR set gets one start instead:

- The module stops eARC with LG's `AUDIO_DisconnectOutputIndex`. LG's "Sndout Disconnect" control
  does the same, but it also tells liblxa not to connect the ES renderer.
- The hook at `sndout_connect_output+0x3a4` leaves out every connect that function makes while the
  lease is held (`skips` counts them). LG's encoded type and gain are still set.
- The hook at the start of `AUDIO_ConnectOutputIndex` leaves out a connect of LG's main audio to eARC
  while `quiet` is 1 (`main_skips`). Later ones are made and counted (`main_connects`). After a track
  switch from AC-3 the sink closes the AC-3 track's renderer, and LG's disconnect ioctl
  (`AUD_MASTER_IOW_DISCONNECT_OUTPUT`) then connects its main audio to an output it finds empty. Under
  the lease that would be a start as MAT, right before the DTS-HD track's ES renderer.
- The player's own connect of its ES renderer starts eARC (`es_connects`). `quiet` is 1 until then
  and 2 after.
- When the lease ends, the module stops what the lease connected, so the next track's ES renderer
  starts eARC from a full stop. If eARC is still empty after LG got its kept word, the module calls
  `sndout_connect_output`. That connects LG's main audio again, but nothing for a player's track or
  after its decoder closed, so there is no extra start before the next track's.
- `es_stock` counts the ES renderers connected while nobody holds the lease, such as an AC-3
  track's.

`dtsddp` asks for this when the `quiet` parameter exists, and waits half a second after the stop.
After a track switch LG's sink (`libgstlxaudiosink.so`) would connect twice all the same: this track's
stream start restarts the last track's renderer, and the caps then open this track's. So while `quiet`
is 1, `dtsddp` turns on the sink's `seamless` property as the stream start passes, and the sink leaves
the restart out. The sink ignores caps equal to the last track's. That can only happen after a track
with the same `acmod` (another DTS-HD or TrueHD track, or stereo AC-3), and there `dtsddp` keeps the
restart as the one start.
`init_4.4.sh` then restarts eARC only for a play that leaves `quiet` at 1.

Status: with the build before this hook, an OLED55CX6LA (04.64.00, Denon over eARC, app
2.109.0) played DTS-HD MA 96/24 as DTS-HD and TrueHD Atmos as TrueHD, but lost sound once
mid-file (LG wrote the PCM word a fourth time) and sometimes after a start or a track switch
(#86). With the hook (app 2.109.1) the same CX played 96/24 for 10 minutes and switched tracks
several times without losing sound. Later plays on it, with app 2.109.3 to 2.109.7, often
started as Dolby, stereo, noise or silence until a jump or a second start. App 2.109.8 stopped
LG's eARC output and started it again one to three seconds into each play. That ended up on
DTS-HD, but the Denon switched modes several times first. With the single start above (app
2.111.0) the Denon switches once and shows DTS-HD, for a 48 kHz and a 96 kHz file, and another
app's sound works afterwards.

Track switches on that CX, both fixed (#86):

- AC-3 to DTS-HD: up to app 2.112.3 the Denon could stay on Dolby Surround while the sound was
  normal. That app leaves the sink's restart out (above), and the ES renderer connected once, but the
  module's `hits` and `overrides` had grown by one more connect than that, of LG's main audio. In QEMU
  LG's disconnect ioctl makes exactly that connect, as MAT, when the AC-3 renderer closes. A DTS-HD
  track that starts from nothing has none, and the Denon shows DTS-HD. The module of app 2.113.1
  leaves it out, and the Denon shows DTS-HD after each switch.
- DTS-HD to AC-3: up to app 2.112.1 the AC-3 sound could be missing. LG's word for the AC-3 track
  started eARC again with the DTS-HD track's renderer, at 8 channels and 192 kHz, just before the
  AC-3 renderer connected. The module of app 2.112.2 leaves that out, and AC-3 had sound in the one
  report with it. If AC-3 is silent again, compare `es_stock` in the report with the last line of
  `earc-route.log`: the same number means that the player never connected the AC-3 renderer.

If the Denon stays on Dolby Surround again, compare the counters in the report's "earc_route during
plays" before and after the switch back. `main_skips` and `es_connects` have to go up by one, and
`main_connects` has to stay. With those numbers eARC started once, from a full stop, and the cause is not
an extra start.

## Building and testing

### Build

```sh
webos25/kmod/build.sh CAPTURE_DIR...            # build and check against kernel captures
webos25/kmod/build.sh --generation 5.4          # compile without captures; repeat the option for more
```

It runs in `debian:12-slim` (GCC 12.2) and writes `out/earc_route-<generation>.ko`. `out/` is
git-ignored: the release ships the copies in `webos25/restore/kmod-out/` (see
[`RELEASING.md`](../../RELEASING.md)). To skip installing the compiler on every run, set
`EARC_BUILD_IMAGE` to an image that has `aarch64-linux-gnu-gcc`, `readelf`, `nm` and
`python3`.

The generations are `5.4`, `6.12`, `4.4`, `4.4-cx` and `6.12-c6`. The last one fits the C6's
`struct module` (exit at 0x478) and is not shipped, because the C6 refuses unsigned modules.
`--generation` keeps the ABI and import checks, but cannot prove that a kernel exports what
the module imports.

Each capture directory holds `kernel.bin`, `kallsyms.txt` and `stock-module.ko`
from one TV. They are private LG files: never commit them (git ignores them
under `test/captures/`). A capture's generation comes from its stock module's vermagic and layout, and
one module is built for each generation present. `kallsyms.txt`
must be what `/proc/kallsyms` shows on the TV. The 6.12 survey captures were
0x10000 too high (a RELA addend proves it; `_stext` is `0xffffffc080010000`, file
offset 0x10000, link base `_text` `0xffffffc080000000`), so they were corrected by
subtracting 0x10000; the originals are kept as `kallsyms.txt.survey`. The build
refuses unless, per generation:

- every stock module of the generation has the vermagic and `struct module` layout in the
  table under [Load](#load-on-the-tv-as-root), and the built module's layout is identical
  (name at offset 24). The 4.4 builds have no exit;
- the built module's `struct kprobe`, `struct pt_regs` and `struct break_hook`
  `_Static_assert`s hold with the generation's `-D` macros (the layout check the
  captures allow: they hold no kprobe instance to measure directly);
- GCC's optimised tree has no `__builtin_unreachable` or `__builtin_trap`;
- the imports are only these, and each one is exported by every kernel of the generation at
  its kallsyms address, with the name spelled exactly:
  - 5.4 and 6.12: `printk` (`_printk` on 6.12), `mutex_lock`, `mutex_unlock`, `msleep`,
    `kthread_create_on_node`, `wake_up_process`, `kthread_stop`, `kthread_should_stop`,
    `param_{set,get}_{uint,ulong}`, `register_kprobe`, `unregister_kprobe`,
    `cpus_read_lock`, `cpus_read_unlock`, `__arch_copy_from_user`;
  - 4.4: `printk`, `kallsyms_lookup_name`, `misc_register`, `misc_deregister`,
    `__copy_from_user`, `get_online_cpus`, `put_online_cpus`, `param_{set,get}_uint`; the C1's also
    `filp_open`, `filp_close`, `kernel_read`, `kernel_write`, `kthread_create_on_node`,
    `wake_up_process`, `kthread_stop`, `kthread_should_stop`, `msleep_interruptible`,
    `ktime_get_mono_fast_ns` (`hdmi.h`), and `do_vfs_ioctl`, looked up by name.

The export table is PREL32 on 5.4 and 6.12 (`struct kernel_symbol` is
`{value, name, namespace}` offsets; 6.12 merges `mutex_lock` into the tail of
`ww_mutex_lock`) and absolute on 4.4. The image base for that proof is
`(_stext & ~0xfffff) + text_offset` from the Image header:
`0xffffffc010088000` on 5.4, `0xffffffc080000000` on 6.12.

No build uses MODVERSIONS (no `__versions`, no CRCs) or BTI, so no `-mbranch-protection`
flag is needed; the 5.4 and 6.12 kernels have PAC on.

### Test

```sh
sh webos25/kmod/test/captures/fetch.sh   # once: firmwares in kernels.tsv -> test/captures/NAME/ (git-ignored)
sh webos25/kmod/test/run.sh             # every suite; those needing captures SKIP without them
```

`kernels.tsv` lists the archive firmwares these tests use, from webOS 6 to 26, with each
zip's sha256. It has no row for 5.4.268-329.ptl4tv.5 (33.31.x) or for the CX's
4.4.84-219.jcl4tvmr.6, and none of its firmwares is one of the oracle kernels below. Those
are private captures, given to `aud-hal/run.sh` as directories in `EARC_C5_DIR`,
`EARC_G5_DIR`, `EARC_EXTRA_DIRS` or `EARC_612_DIRS`. Any of the four works for any capture.

`loader/captures.sh` runs the shipped loader on each
capture's own stock module and kallsyms: a kernel the boot script accepts must
get its generation's `.ko` and every symbol. `aud-hal/run.sh` passes every directory
to the decode test with the sha256 of its `kernel.bin` (`--kernel SHA256 DIR`).
Without captures it prints `SKIP` and passes. With them, the test applies the
oracle table keyed by that sha256, so an oracle never meets another image:

- 5.4: C5 33.31.68 (hand-derived) and G5 33.31.69 (Glasshouse's values). There
  is no eARC oracle row for a C5 33.31.69, or for any kernel 5.4.268-329.ptl4tv.2
  (33.22.x) image: that one decodes and prints its eARC route values with no
  oracle, and has an HDMI oracle row only (see below). A kernel never run on a
  TV, ptl4tv.2 included, is checked by the host test alone;
- 6.12: C5 43.21.73 and 43.21.77, G5 43.21.71 and 43.21.77, G2 43.21.74, each
  derived from its corrected `kallsyms.txt` and disassembly;
- every other image is decoded and printed without an oracle.

For each oracle kernel it asserts every derived value, including the clock
layout and the image link base. On the first oracle kernel of each generation
it runs refusal tests that mutate one instruction (or the loader's
`mutex_lock` address) and require a specific refusal, including an
`output_set_earc_on` whose clock-call argument is unknown and never loaded
from the output (the rate on 5.4, the channel count on 6.12: both sides
unknown must not match); on 6.12 also: the channel callback load removed, the
rate/channel store removed, moved onto the flag, or moved so the channel count
reaches +0x80.
Removing the `sub` of the 6.12 index scaling is not a refusal: the stride, the
mutex and the entry loads then agree on 0x80, so the test asserts that the
decoder follows the code to 0x80. It also checks that C5 and G5 differ exactly
where expected in each generation (rate +104/+96, acmod +108/+100, NONPCM
+68/+60) and that a family's 5.4 and 6.12 kernels differ exactly in the clock
layout (stride 0x60/0x70, mutex +0x38/+0x48, callback +32/+40, object rate
+12/+8, channel count none/+12) and in no HAL offset.

The HDMI set has its own sha-keyed oracle, asserted whenever its image is given,
with or without an eARC oracle for it: the kernels above plus the tester's
CS kernel (G2 33.31.68, whose values are also the ones its `.ko` files use) and
G2 33.22.95 (kernel 5.4.268-329.ptl4tv.2, derived by hand from its disassembly).
The other rows were checked against an independent static derivation. Each row
also holds ADEC 0's three addresses: the slot array's own base plus 8, 10 and 20,
which equal ADEC 1's minus the 96-byte stride in every row (C5 33.31.68: codec
`...a24c`, open `...a240`, started `...a242`). `_set_output`
of every capture must pass the validity rule with its kallsyms size (2308 to
2544 bytes). The break-hook walk runs on each image (the list is empty before
boot) and on lists built in test memory: complete with both kprobe handlers,
leaving the image, longer than the cap, a misaligned `next`. Refusal tests, on
the first oracle kernel of each generation, each require their own reason: the
gate changed to a third value; `brk #4` on the gate, at the `_set_output` entry
and at both probed `_cb_output_status` sites; `brk #0x800` there not counted;
the mask load from a non-argument register; a second mask candidate; the ADEC
scaling changed (in either function), its bound check removed or changed to
`b.ge` (a signed `b.gt` must still derive the same ADEC 1), the codec store
removed, a second store through the slot; the acceptance branch condition
changed, a second acceptance compare, the name load removed; the list-head load
removed.

The active-mode decision logic (`earc_probe.h`) is tested off-TV through the same
code the module runs: the break-hook decision on synthetic lists walked by
`earc_hdmi_walk_list` (already registered, register, a node answering #4 or #6,
immediate/mask unknown, an incomplete walk); the HDMI and app-lease
`_set_output` policies over a table of cases;
`earc_adec_slot` (slot 0 and slot 1 for index 0 and 1, nothing for any other
index); the DTS-HD slot choice (only the matched decoder's slot after a match,
either slot before one, never a slot above 1); the gate "restore only what we wrote" rule; and `earc_mode_refusal`
when an item the session depends on is missing.

The DTS-HD decisions are tested on every kernel given, oracle or not: the sites
and registers derive and the session accepts the stock image; the probed words
are `cmp wC,#bound`, `str wC,[xOutput,..]` and the name load; the acceptance
acts for codec 7 on the eARC output with ADEC 1 started on 51 and not for the
bound, codecs 5 and 8, the optical output, ADEC on 48 or stopped; the probe
registers are codec w6, output x19, name index x4 and name destination x7; the
name decision substitutes for 7 and the first index past that kernel's table
and keeps every index inside it; the substitute, `table[entries-1]`, is the
in-image string `"???"`. `earc_hd_refusal` has one test per reason on a
synthetic layout (a breakpoint, the compare not derived, ADEC not derived, a
bound of 7, no output register, a load into xzr, a PC-relative instruction at
the compare and at the name load, a table of 4 entries or none), and on the first oracle kernel of each generation three
mutations of the real function (breakpoints at both sites, the name load
removed, `mov x19,x2` changed so the store's base is not argument 2).

### Adding a kernel

The loader does not list releases: it checks the running kernel (see
[Load](#load-on-the-tv-as-root)), so a new release of a known generation needs no loader
change. The app does list the releases that have run on a TV, and asks for a second press
on any other. These steps add a release to the host test, which is what qualifies a kernel
before a TV run, and then to the app:

1. Read the user's release from `uname -r`, or from `KERNEL_RELEASE=` in the
   output of `webos25/restore/report-tv.sh` (report version 5 and later).
2. Find firmwares on that release in the firmware archive index,
   `https://tv.slada.sk/processed_fw.json`: each EPK entry has a `kernelVersion`
   field. Match the user's board by `firmwareotaID`, not by the version string.
3. Add a row to `test/captures/kernels.tsv` (the zip's `relativePath` and
   `zipFileSha256`) and run `sh test/captures/fetch.sh NAME`. It checks the sha256
   and extracts `kernel.bin`, `kallsyms.txt` and `stock-module.ko`.
4. Run `webos25/kmod/build.sh CAPTURE_DIR...` (it runs `build.py`'s ABI, import
   and export checks against the capture).
5. Add the image to `test/aud-hal/decode.c`: an oracle row for the eARC values and an
   HDMI oracle row, derived independently of the decoder, keyed by the
   `kernel.bin` sha256. Run `sh test/aud-hal/run.sh` and check that the refusal
   tests still fail on a mutated instruction.
6. Once a TV has run the module on it, add the release to `w25_kmod_refusal` in
   `webos25/restore/init_dts25.sh`, run `webos25/restore/sync-init.sh`, and add it to
   [Status](#status). Until then it stays listed there as host-tested only.

