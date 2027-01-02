/* SPDX-License-Identifier: GPL-2.0-only */
/* Shared types a target uses to describe its hooks: where, what to check, what to change. */
#ifndef EARC_CORE_HOOK_H
#define EARC_CORE_HOOK_H

typedef unsigned char u8;
typedef unsigned int u32;
typedef unsigned long u64;
typedef long s64;

/* x0..x30, sp, pc (+256), pstate (+264): the user_pt_regs prefix, ABI on 4.4, 5.4 and 6.12. */
struct target_pt_regs { u64 regs[31]; u64 sp; u64 pc; u64 pstate; };
_Static_assert(__builtin_offsetof(struct target_pt_regs, pc) == 256, "pt_regs pc");
_Static_assert(__builtin_offsetof(struct target_pt_regs, pstate) == 264, "pt_regs pstate");

#define EARC_BRK_IMMEDIATE 0x4c31U
#define EARC_BRK_INSTRUCTION (0xd4200000U | (EARC_BRK_IMMEDIATE << 5))

enum earc_when {
    EARC_WHEN_EARC_PORT = 1,  /* eARC on, the lease is the main audio (any lease with HBR), x[reg] == value */
    EARC_WHEN_LEASE,          /* the lease is the main audio */
    EARC_WHEN_LEASE_DEVICE,   /* *(u32 *)(*(u64 *)(x[reg] + a) + b) is the leased renderer */
    EARC_WHEN_HBR,            /* HBR configured (an es_* parameter set), any lease */
    EARC_WHEN_QUIET,          /* EARC_WHEN_HBR, and the lease was taken with the option q (core.h) */
};
enum earc_action {
    EARC_SET_REG = 1,  /* x[reg] = value; counts overrides */
    EARC_CLEAR_U64,    /* *(u64 *)(x[reg] + a) = 0 if set; counts mix_clears */
    EARC_CARRIER,      /* sp + a holds an SRC format: keep 192k/8ch/16bit; counts src_fixes */
    EARC_CONNECT_LEASED, /* x22 = 0, x[reg] = value, u32 at sp + a and x0 = leased renderer, x1 = 7, x2 = 2,
                          * resume at function + jump instead of the replaced instruction; counts overrides */
    EARC_ES_FORCE,       /* u32s at sp + a and sp + a + 8 = es_out and es_ch, each only when set; counts overrides */
    EARC_ES_RATE,        /* x[reg] = es_rate, only when set; counts overrides, and with EARC_TARGET_QUIET the
                          * ES renderer's connects: es_connects under a lease, es_stock without one */
    EARC_HOLD_WORD,      /* EARC_CLEAR_U64 on the mix flag of the eARC word at x[reg] + a (st, ct, cn, sr, mo as
                          * u64), but a PCM word (st 2, ct 1) becomes 2,5,0,0,0 and is kept for the lease's end;
                          * counts word_holds. Only for a target that defines EARC_TARGET_HOLD_WORD */
    EARC_SKIP,           /* resume at function + jump; counts skips. Only for a target that defines EARC_TARGET_QUIET */
    EARC_MAIN_CONNECT,   /* LG's connect of device x0, whose kind (2: an ES renderer) is the u32 at x0 + a, to the
                          * output in the third u32 at x1. For eARC and any other kind than an ES renderer: while
                          * quiet is 1, x0 = 0 and resume at function + jump, its ret (counts main_skips); otherwise
                          * let through (counts main_connects). Only for a target that defines EARC_TARGET_QUIET */
    /* Need no lease. Only for a target that defines EARC_TARGET_HDMI (its hdmi.h): */
    EARC_HDMI_INFO,      /* sp + a holds the receiver's audio info for port x[reg]; value 1: LG's service polls */
    EARC_HDMI_FORMAT,    /* x[reg] is the eARC transmitter's format, 0 PCM or 1 compressed */
    EARC_HDMI_LOG,       /* x2 is a line the audio DSP logged by itself, w0 its core (3: the output's) */
    EARC_HDMI_HOLD,      /* the receiver's format detectors were just read (hold.h); value 1: in its interrupt */
    EARC_OPTICAL_CONNECT, /* LG connects optical with the encoded type in w0, for the output type x[reg] (optical.h) */
    EARC_OPTICAL_AGAIN,  /* LG's handler of the optical output type was given one (optical.h) */
    EARC_OPTICAL_PACK,   /* LG sets up the HDMI input of decoder x[reg] for the codec in w0 (optical.h) */
};

#define WHEN_EARC_PORT(r, v) .when = EARC_WHEN_EARC_PORT, .when_reg = r, .when_value = v
#define WHEN_LEASE() .when = EARC_WHEN_LEASE
#define WHEN_LEASE_DEVICE(r, x, y) .when = EARC_WHEN_LEASE_DEVICE, .when_reg = r, .when_a = x, .when_b = y
#define WHEN_HBR() .when = EARC_WHEN_HBR
#define WHEN_QUIET() .when = EARC_WHEN_QUIET
#define SET_REG(r, v) .action = EARC_SET_REG, .reg = r, .value = v
#define CLEAR_U64(r, x) .action = EARC_CLEAR_U64, .reg = r, .a = x
#define HOLD_WORD(r, x) .action = EARC_HOLD_WORD, .reg = r, .a = x
#define CARRIER(x) .action = EARC_CARRIER, .a = x
#define ES_FORCE(x) .action = EARC_ES_FORCE, .a = x
#define ES_RATE(r) .action = EARC_ES_RATE, .reg = r
#define SKIP(to) .action = EARC_SKIP, .jump = to
#define MAIN_CONNECT(x, to) .action = EARC_MAIN_CONNECT, .a = x, .jump = to
#define HDMI_INFO(r, x, poll) .action = EARC_HDMI_INFO, .reg = r, .a = x, .value = poll
#define HDMI_FORMAT(r) .action = EARC_HDMI_FORMAT, .reg = r
#define HDMI_LOG() .action = EARC_HDMI_LOG
#define HDMI_HOLD(interrupt) .action = EARC_HDMI_HOLD, .value = interrupt
#define OPTICAL_CONNECT(r) .action = EARC_OPTICAL_CONNECT, .reg = r
#define OPTICAL_AGAIN() .action = EARC_OPTICAL_AGAIN
#define OPTICAL_PACK(r) .action = EARC_OPTICAL_PACK, .reg = r
#define CONNECT_LEASED(r, v, x, to) .action = EARC_CONNECT_LEASED, .reg = r, .value = v, .a = x, .jump = to

/* function is an EF_ index of the target's EARC_FUNCTIONS; the site, its address + offset,
 * holds word (pinned by the function's shape), which then runs from a resume slot. */
struct earc_hook {
    u8 function;
    u32 offset, word;
    u8 when, when_reg, action, reg;
    u32 when_value, when_a, when_b, value, a, jump;
};

/* The replaced instruction runs from a slot in module text, so it must not be PC-relative. */
#define EARC_RELOCATABLE(word) \
    (((word) & 0x1f000000U) != 0x10000000U && ((word) & 0x3b000000U) != 0x18000000U && \
     ((word) & 0x7c000000U) != 0x14000000U && ((word) & 0xff000010U) != 0x54000000U && \
     ((word) & 0x7e000000U) != 0x34000000U && ((word) & 0x7e000000U) != 0x36000000U && \
     ((word) & 0xfe000000U) != 0xd6000000U && ((word) & 0xff000000U) != 0xd4000000U)

#endif
