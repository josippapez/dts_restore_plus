/* SPDX-License-Identifier: GPL-2.0-only */
/* False format changes at the HDMI receiver, on the input that hdmi names (included by hdmi.h).
 * LG's receiver takes any F872 4E1F in the samples for the start of an IEC 61937 burst and reads the
 * next word, Pc, as the format. LG's driver believes one such reading, mutes and qualifies the input
 * again for 0.75 s: a dropout, and in PCM sometimes silence for good. While hdmi_hold_ms is not 0:
 * - The channel status says "not PCM": a new format is passed on only once it has lasted that long.
 * - It says PCM: only a Pc as a real stream has it is passed on, because some sources send DTS or Dolby
 *   without setting the status, and LG finds those by their Pc. After a match in music Pc is a sample.
 * Real starts and stops change the channel status, which samples cannot, and pass at once.
 * One hook is in a hard interrupt: registers, atomics and the NMI-safe clock only. */
#ifndef EARC_TARGET_LEGACY_AUDIO_HOLD_H
#define EARC_TARGET_LEGACY_AUDIO_HOLD_H

/* 0 is off. The app sets 150: a false MAT format lasts up to 80 ms, and LG polls every 30. */
static u32 hdmi_hold_ms, hdmi_holds, hdmi_hold_passed, hdmi_pcm_holds;

/* The two detectors LG reads, and per detector the accepted reading (channel status byte << 32 | format
 * word; 0: none, a status that is not PCM is not 0), the start of a run of other formats (0: none), and in
 * PCM the last format passed on and whether a false one is held. */
enum { HOLD_TOP, HOLD_PATH, HOLD_DETECTORS };
static struct { u64 accepted, since; u32 pcm, pcm_held; } hold[HOLD_DETECTORS];

static void hold_reset(void)
{
    u32 index;
    for (index = 0; index < HOLD_DETECTORS; index++) {
        __atomic_store_n(&hold[index].accepted, 0, __ATOMIC_RELAXED);
        __atomic_store_n(&hold[index].since, 0, __ATOMIC_RELAXED);
        __atomic_store_n(&hold[index].pcm, 0, __ATOMIC_RELAXED);
        __atomic_store_n(&hold[index].pcm_held, 0, __ATOMIC_RELAXED);
    }
}

/* A format LG's driver plays, without the detector's error flag. Not null, pause or an unknown one. */
static int hold_format(u32 word)
{
    u32 type = word & 0x1f;
    return !(word & 0x80) && (type == 1 || (type >= 4 && type <= 13) || type == 17 || (type >= 19 && type <= 23));
}

/* A Pc as real streams have it: stream 0, no error, no reserved bit, and only AC-3 (its bsmod) and
 * DTS-HD (its period) with anything in bits 8 to 12. 56 of the 65536 values are. */
static int hold_real(u32 word)
{
    u32 type = word & 0x1f, more = type == 1 ? 0x700 : type == 17 ? 0x1f00 : 0;
    return (hold_format(word) || type == 3) && !(word & ~(0x1f | more));
}

/* One reading of a detector: *status bit 1 is "not PCM". Two CPUs may be here at once: what they
 * race on is one count or one start of a run. */
static void hold_reading(u32 detector, u64 *status, u64 *format)
{
    u32 ms = __atomic_load_n(&hdmi_hold_ms, __ATOMIC_RELAXED);
    u64 accepted, since, now, reading = *status << 32 | (u32)*format;
    if (!ms) {
        hold_reset();
        return;
    }
    if (!(*status & 2)) {
        if (!(u32)*format || hold_real((u32)*format)) {
            __atomic_store_n(&hold[detector].pcm, (u32)*format, __ATOMIC_RELAXED);
            __atomic_store_n(&hold[detector].pcm_held, 0, __ATOMIC_RELAXED);
        } else {
            if (!__atomic_exchange_n(&hold[detector].pcm_held, 1, __ATOMIC_RELAXED))
                __atomic_add_fetch(&hdmi_pcm_holds, 1, __ATOMIC_RELAXED);
            *format = __atomic_load_n(&hold[detector].pcm, __ATOMIC_RELAXED);
        }
        __atomic_store_n(&hold[detector].accepted, 0, __ATOMIC_RELAXED);
        __atomic_store_n(&hold[detector].since, 0, __ATOMIC_RELAXED);
        return;
    }
    __atomic_store_n(&hold[detector].pcm, 0, __ATOMIC_RELAXED);
    __atomic_store_n(&hold[detector].pcm_held, 0, __ATOMIC_RELAXED);
    accepted = __atomic_load_n(&hold[detector].accepted, __ATOMIC_RELAXED);
    if (accepted && hold_format((u32)accepted) && ((u32)accepted ^ (u32)reading) & 0x1f9f) {
        now = ktime_get_mono_fast_ns();
        since = __atomic_load_n(&hold[detector].since, __ATOMIC_RELAXED);
        if (!since) {
            since = now;
            __atomic_store_n(&hold[detector].since, now, __ATOMIC_RELAXED);
            __atomic_add_fetch(&hdmi_holds, 1, __ATOMIC_RELAXED);
        }
        /* Signed: another CPU may have started the run just after this one read the clock. */
        if ((s64)(now - since) <= (s64)(ms * HDMI_MS)) {
            *status = accepted >> 32;
            *format = (u32)accepted;
            return;
        }
        __atomic_add_fetch(&hdmi_hold_passed, 1, __ATOMIC_RELAXED);
    }
    __atomic_store_n(&hold[detector].since, 0, __ATOMIC_RELAXED);
    __atomic_store_n(&hold[detector].accepted, reading, __ATOMIC_RELAXED);
}

/* interrupt: HDMI21_HAL_Rx_Check_CSDIrq (x20 = the port's state; w23 and w0 = w24 the reading).
 * Otherwise HDMI21_HAL_Rx_Get_AudioType (x19 the state; w25 and w0 = w26 the same reading, w28 and w27
 * the other detector's, which LG uses while the state's byte 0xea6 says the input is not HBR). */
static void hold_apply(struct target_pt_regs *regs, int interrupt)
{
    u64 state = regs->regs[interrupt ? 20 : 19];
    u32 input = __atomic_load_n(&earc_hdmi, __ATOMIC_RELAXED);
    if (!input || *(u32 *)(state + 4) != 4 - input)
        return;
    hold_reading(HOLD_TOP, &regs->regs[interrupt ? 23 : 25], &regs->regs[0]);
    regs->regs[interrupt ? 24 : 26] = regs->regs[0];
    if (!interrupt && !*(u8 *)(state + 0xea6))
        hold_reading(HOLD_PATH, &regs->regs[28], &regs->regs[27]);
}

#endif
