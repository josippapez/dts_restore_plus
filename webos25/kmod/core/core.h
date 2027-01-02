/* SPDX-License-Identifier: GPL-2.0-only */
/* Shared core for BRK targets: policy gates, hook-table dispatch, the shape check, patching
 * and the module entry. Included after a platform and a target. */
#ifndef EARC_CORE_H
#define EARC_CORE_H

#include "module.h"
extern struct target_module __this_module;

#define EARC_HOOK_COUNT (sizeof earc_hooks / sizeof earc_hooks[0])

static u32 earc_enabled = 1, earc_hits, earc_overrides, earc_mix_clears, earc_src_fixes;
/* HBR parameters; 0 leaves LG's value, and HBR is configured while any is set. */
static u32 earc_es_out, earc_es_ch, earc_es_rate;
static u32 earc_loaded, earc_hbr_armed;
static struct earc_code earc_fns[EF_COUNT];
static u64 earc_sites[EARC_HOOK_COUNT];
/* Per hook: the replaced instruction, then B back to the next one; UDF until filled at load. */
#ifdef EARC_TARGET_HDMI
#define EARC_SLOT_MAX 16
#define EARC_SLOT_WORDS "32"
#else
#define EARC_SLOT_MAX 8
#define EARC_SLOT_WORDS "16"
#endif
_Static_assert(sizeof earc_hooks / sizeof earc_hooks[0] <= EARC_SLOT_MAX, "too many hooks");
__asm__(".pushsection .text\n.balign 8\nearc_slots:\n.fill " EARC_SLOT_WORDS ", 4, 0\n.popsection\n");
extern u32 earc_slots[EARC_SLOT_MAX][2];
#define EARC_LEASE_COPY_BYTE(to, from) earc_platform_copy_byte(to, from)
#ifdef EARC_TARGET_HOLD_WORD
/* The PCM word LG last asked for under the lease: bit 63, mix << 40, channels << 32, rate. 0: none. */
static u64 earc_held_word;
static u32 earc_word_holds;
static void earc_word_release(void);
#endif
#ifdef EARC_TARGET_QUIET
/* 1: eARC is stopped for a lease taken with the option q. 2: the lease's ES renderer started it.
 * es_stock counts the ES renderers connected without a lease, such as an AC-3 track's. main_skips
 * and main_connects count LG's connects of its main audio to eARC under a lease: left out, made. */
static u32 earc_quiet, earc_skips, earc_es_connects, earc_es_stock, earc_main_skips, earc_main_connects;
static void earc_quiet_set(int wanted);
#define EARC_LEASE_OPTION(option) earc_quiet_set((option) == 'q')
#endif
#ifdef EARC_TARGET_HOLD_WORD
static void earc_released(void);
#define EARC_LEASE_RELEASED(previous) earc_released()
#endif
#include "lease.h"

static int earc_hbr(void)
{
    return (__atomic_load_n(&earc_es_out, __ATOMIC_RELAXED) | __atomic_load_n(&earc_es_ch, __ATOMIC_RELAXED)
            | __atomic_load_n(&earc_es_rate, __ATOMIC_RELAXED)) != 0;
}

static int earc_hook_wanted(const struct earc_hook *hook, const struct target_pt_regs *regs, u32 leased)
{
    u64 base;
    if (!__atomic_load_n(&earc_enabled, __ATOMIC_RELAXED) || !leased)
        return 0;
    switch (hook->when) {
    case EARC_WHEN_EARC_PORT:
        return *earc_on && (leased - 1 == *earc_main_index || earc_hbr())
            && (u32)regs->regs[hook->when_reg] == hook->when_value;
    case EARC_WHEN_LEASE:
        return leased - 1 == *earc_main_index;
    case EARC_WHEN_HBR:
        return earc_hbr();
#ifdef EARC_TARGET_QUIET
    case EARC_WHEN_QUIET:
        return earc_hbr() && __atomic_load_n(&earc_quiet, __ATOMIC_ACQUIRE);
#endif
    case EARC_WHEN_LEASE_DEVICE:
        base = regs->regs[hook->when_reg];
        base = base ? *(u64 *)(base + hook->when_a) : 0;
        return base && *(u32 *)(base + hook->when_b) == leased - 1;
    }
    return 0;
}

#ifdef EARC_TARGET_HOLD_WORD
/* The lease is gone (lease.h, the holder's close): LG's own handler now takes the word it was
 * not given. It reads its second argument's five values only. Process context. */
static void earc_word_release(void)
{
    u64 request[14], held = __atomic_exchange_n(&earc_held_word, 0, __ATOMIC_ACQ_REL);
    if (!held)
        return;
    request[9] = 2;
    request[10] = 1;
    request[11] = (held >> 32) & 0xff;
    request[12] = (u32)held;
    request[13] = (held >> 40) & 1;
    ((int (*)(void *, u64 *))earc_fns[EARC_TARGET_HOLD_WORD].address)(0, request);
}
#endif

#ifdef EARC_TARGET_QUIET
static void earc_port_stop(void)
{
    u64 device = *earc_port_device;
    if (device)
        ((int (*)(u64, u32, u32))earc_fns[EF_AUDIO_DisconnectOutputIndex].address)(device, *earc_main_index, 3);
}

/* One eARC start for a leased HBR stream. Under the lease every LG call of sndout_connect_output
 * connects eARC, as MAT, before the player's ES renderer exists or with the last track's, and each
 * connect stops and starts eARC back to back: a receiver changes mode at each, and the DSP lines
 * its lanes up only from a full stop (#86). So eARC is stopped here, EARC_SKIP leaves those
 * connects out, and the player's own connect of its ES renderer starts it. After a track switch
 * liblxa first disconnects the last track's ES renderer, and LG's disconnect ioctl then connects the
 * main audio to an output left empty: EARC_MAIN_CONNECT leaves that out. With the lease gone and
 * eARC empty, LG connects its main audio, but nothing for a player's track or, unless it mixes,
 * with no decoder: liblxa connects those. LG's Sndout Disconnect would also tell liblxa not to
 * connect the ES renderer. Process context. */
static void earc_quiet_set(int wanted)
{
    u32 previous;
    wanted = wanted && earc_hbr_armed && earc_hbr() && *earc_on && __atomic_load_n(&earc_enabled, __ATOMIC_RELAXED);
    previous = __atomic_exchange_n(&earc_quiet, (u32)wanted, __ATOMIC_ACQ_REL);
    if (wanted)
        earc_port_stop();
    else if (previous && !*earc_port_device)
        ((void (*)(u32))earc_fns[EF_sndout_connect_output].address)(*earc_main_index);
}
#endif

#ifdef EARC_TARGET_HOLD_WORD
/* The word before the connect: LG's handler connects eARC itself when the word changes. What a
 * quiet lease connected has the HBR shape, so it is stopped first. The next track's ES renderer
 * then starts from a full stop, and liblxa logs the old one's failed disconnect and goes on. */
static void earc_released(void)
{
#ifdef EARC_TARGET_QUIET
    if (__atomic_load_n(&earc_quiet, __ATOMIC_ACQUIRE))
        earc_port_stop();
#endif
    earc_word_release();
#ifdef EARC_TARGET_QUIET
    earc_quiet_set(0);
#endif
}
#endif

#ifdef EARC_TARGET_HDMI
#include EARC_TARGET_HDMI
#else
#define EARC_HDMI_FUNCTION EF_COUNT
#define EARC_HDMI_HOOK EARC_HOOK_COUNT
#endif

/* Returns the address to resume at instead of the resume slot, or 0. */
static u64 earc_hook_apply(const struct earc_hook *hook, struct target_pt_regs *regs, u32 leased)
{
    u32 *format, out, channels, rate, changed;
    u64 *field;
    switch (hook->action) {
    case EARC_SET_REG:
        if ((u32)regs->regs[hook->reg] != hook->value)
            __atomic_add_fetch(&earc_overrides, 1, __ATOMIC_RELAXED);
        regs->regs[hook->reg] = hook->value;
        break;
    case EARC_CLEAR_U64:
        field = regs->regs[hook->reg] ? (u64 *)(regs->regs[hook->reg] + hook->a) : 0;
        if (field && *field) {
            *field = 0;
            __atomic_add_fetch(&earc_mix_clears, 1, __ATOMIC_RELAXED);
        }
        break;
#ifdef EARC_TARGET_HOLD_WORD
    case EARC_HOLD_WORD:
        field = regs->regs[hook->reg] ? (u64 *)(regs->regs[hook->reg] + hook->a) : 0;
        if (!field)
            break;
        if ((u32)field[0] == 2 && (u32)field[1] == 1 && (u32)field[2] <= 8 && (u32)field[3] <= 192000
            && (u32)field[4] <= 1) {
            __atomic_store_n(&earc_held_word, 1UL << 63 | (u64)(u32)field[4] << 40 | (u64)(u32)field[2] << 32
                             | (u32)field[3], __ATOMIC_RELEASE);
            field[1] = 5;
            field[2] = field[3] = field[4] = 0;
            __atomic_add_fetch(&earc_word_holds, 1, __ATOMIC_RELAXED);
            break;
        }
        /* Any other word is LG's for what plays next, except the route's own 2,5,0,0,0. */
        if ((u32)field[0] != 2 || (u32)field[1] != 5 || field[2] || field[3] || field[4])
            __atomic_store_n(&earc_held_word, 0, __ATOMIC_RELEASE);
        if (field[4]) {
            field[4] = 0;
            __atomic_add_fetch(&earc_mix_clears, 1, __ATOMIC_RELAXED);
        }
        break;
#endif
    case EARC_CARRIER:
        format = (u32 *)(regs->sp + hook->a);
        if (format[0] == 192000 && format[1] == 8 && format[2] == 16) {
            format[5] = 192000;
            format[6] = 8;
            format[7] = 16;
            __atomic_add_fetch(&earc_src_fixes, 1, __ATOMIC_RELAXED);
        }
        break;
    case EARC_ES_FORCE:
        format = (u32 *)(regs->sp + hook->a);
        out = __atomic_load_n(&earc_es_out, __ATOMIC_RELAXED);
        channels = __atomic_load_n(&earc_es_ch, __ATOMIC_RELAXED);
        changed = (out && (format[0] != out || *earc_arc_format != out)) || (channels && format[2] != channels);
        if (out)
            format[0] = *earc_arc_format = out;
        if (channels)
            format[2] = channels;
        if (changed)
            __atomic_add_fetch(&earc_overrides, 1, __ATOMIC_RELAXED);
        break;
    case EARC_ES_RATE:
#ifdef EARC_TARGET_QUIET
        /* Only an ES renderer's connect comes here. */
        changed = 1;
        __atomic_compare_exchange_n(&earc_quiet, &changed, 2, 0, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED);
        __atomic_add_fetch(&earc_es_connects, 1, __ATOMIC_RELAXED);
#endif
        rate = __atomic_load_n(&earc_es_rate, __ATOMIC_RELAXED);
        if (rate && (u32)regs->regs[hook->reg] != rate) {
            regs->regs[hook->reg] = rate;
            __atomic_add_fetch(&earc_overrides, 1, __ATOMIC_RELAXED);
        }
        break;
    case EARC_CONNECT_LEASED:
        regs->regs[22] = 0;
        regs->regs[hook->reg] = hook->value;
        *(u32 *)(regs->sp + hook->a) = leased - 1;
        regs->regs[0] = leased - 1;
        regs->regs[1] = 7;
        regs->regs[2] = 2;
        __atomic_add_fetch(&earc_overrides, 1, __ATOMIC_RELAXED);
        return earc_fns[hook->function].address + hook->jump;
#ifdef EARC_TARGET_QUIET
    case EARC_SKIP:
        __atomic_add_fetch(&earc_skips, 1, __ATOMIC_RELAXED);
        return earc_fns[hook->function].address + hook->jump;
    case EARC_MAIN_CONNECT:
        if (!regs->regs[0] || ((u32 *)regs->regs[1])[2] != 3 || *(u32 *)(regs->regs[0] + hook->a) == 2)
            break;
        if (__atomic_load_n(&earc_quiet, __ATOMIC_ACQUIRE) != 1) {
            __atomic_add_fetch(&earc_main_connects, 1, __ATOMIC_RELAXED);
            break;
        }
        __atomic_add_fetch(&earc_main_skips, 1, __ATOMIC_RELAXED);
        regs->regs[0] = 0;
        return earc_fns[hook->function].address + hook->jump;
#endif
    }
    return 0;
}

/* BRK exception context: touches the saved registers and LG's own structures only. */
static int earc_break(struct target_pt_regs *regs, unsigned int syndrome)
{
    unsigned int index;
    u32 leased;
    u64 resume;
    if (!regs || syndrome != (0xf2000000U | EARC_BRK_IMMEDIATE) || (regs->pstate & 15) != 5)
        return 1;
    for (index = 0; index < EARC_HOOK_COUNT; index++) {
        const struct earc_hook *hook = &earc_hooks[index];
        if (regs->pc != earc_sites[index])
            continue;
        /* Read once: a release in between must not turn the index into -1. */
        leased = APP_ROUTE();
        resume = earc_hook_wanted(hook, regs, leased) ? earc_hook_apply(hook, regs, leased) : 0;
#ifdef EARC_TARGET_HDMI
        if (__atomic_load_n(&earc_enabled, __ATOMIC_RELAXED))
            hdmi_apply(hook, regs, leased);
#endif
#ifdef EARC_TARGET_QUIET
        if (!leased && hook->action == EARC_ES_RATE)
            __atomic_add_fetch(&earc_es_stock, 1, __ATOMIC_RELAXED);
#endif
        regs->pc = resume ? resume : (u64)earc_slots[index];
        __atomic_add_fetch(&earc_hits, 1, __ATOMIC_RELAXED);
        return 0;
    }
    return 1;
}

/* What the load checks and arms, and what HBR adds while it is configured. */
static const struct earc_part {
    unsigned int function, functions, hook, hooks;
} earc_base = {0, EARC_HBR_FUNCTION, 0, EARC_HBR_HOOK},
  earc_hbr_part = {EARC_HBR_FUNCTION, EARC_HDMI_FUNCTION, EARC_HBR_HOOK, EARC_HDMI_HOOK};

/* Every function by name, sized up to the next symbol, of the analysed shape; then the
 * target's data and the resume slots. The first mismatch, or 0. */
static const char *earc_verify(const struct earc_part *part)
{
    unsigned int index;
    const char *mismatch;
    for (index = part->function; index < part->functions; index++) {
        unsigned long size = 0, offset = 1;
        earc_fns[index].address = kallsyms_lookup_name(earc_functions[index].name);
        if (earc_fns[index].address)
            earc_platform_symbol_size(earc_fns[index].address, &size, &offset);
        if (offset || size != 4UL * earc_functions[index].count)
            return earc_functions[index].name;
        earc_fns[index].words = (const u32 *)earc_fns[index].address;
        earc_fns[index].count = earc_functions[index].count;
    }
    mismatch = earc_check(earc_fns, part->function, part->functions);
#ifdef EARC_TARGET_HDMI
    if (part->function >= EARC_HDMI_FUNCTION) {
        if (mismatch || (mismatch = part->function == EARC_HDMI_FUNCTION ? earc_target_derive_hdmi(earc_fns)
                                                                         : earc_target_derive_optical(earc_fns)))
            return mismatch;
    } else
#endif
    if (mismatch || (mismatch = part == &earc_base ? earc_target_derive(earc_fns) : earc_target_derive_hbr(earc_fns)))
        return mismatch;
    for (index = part->hook; index < part->hooks; index++) {
        const struct earc_hook *hook = &earc_hooks[index];
        u64 site = earc_fns[hook->function].address + hook->offset, slot = (u64)&earc_slots[index][1];
        s64 back = (s64)(site + 4 - slot);
        if (hook->offset + 4 > 4 * earc_fns[hook->function].count || !EARC_RELOCATABLE(hook->word)
            || (hook->action == EARC_CONNECT_LEASED && hook->jump + 4 > 4 * earc_fns[hook->function].count)
#ifdef EARC_TARGET_QUIET
            || ((hook->action == EARC_SKIP || hook->action == EARC_MAIN_CONNECT) && hook->jump + 4 > 4 * earc_fns[hook->function].count)
#endif
            || back >= (1L << 27) || back < -(1L << 27))
            return earc_functions[hook->function].name;
        earc_sites[index] = site;
    }
    return 0;
}

static int earc_sites_hold(const struct earc_part *part, int brk)
{
    unsigned int index;
    for (index = part->hook; index < part->hooks; index++)
        if (*(volatile u32 *)earc_sites[index] != (brk ? EARC_BRK_INSTRUCTION : earc_hooks[index].word))
            return 0;
    return 1;
}

static int earc_patch_sites(const struct earc_part *part, int brk)
{
    void *addresses[EARC_HOOK_COUNT];
    u32 words[EARC_HOOK_COUNT];
    unsigned int index, count = 0;
    for (index = part->hook; index < part->hooks; index++) {
        addresses[count] = (void *)earc_sites[index];
        words[count++] = brk ? EARC_BRK_INSTRUCTION : earc_hooks[index].word;
    }
    return earc_platform_patch(addresses, words, count);
}

/* Module text is read-only by now: the slots go through the kernel's own text patcher. */
static int earc_fill_slots(const struct earc_part *part)
{
    void *addresses[2 * EARC_HOOK_COUNT];
    u32 words[2 * EARC_HOOK_COUNT];
    unsigned int index, count = 0;
    for (index = part->hook; index < part->hooks; index++) {
        u64 slot = (u64)earc_slots[index];
        addresses[count] = (void *)slot;
        words[count++] = earc_hooks[index].word;
        addresses[count] = (void *)(slot + 4);
        words[count++] = 0x14000000U | (u32)(((earc_sites[index] - slot) >> 2) & 0x3ffffffU);
    }
    if (earc_platform_patch(addresses, words, count))
        return -1;
    for (index = 0; index < count; index++)
        if (*(volatile u32 *)addresses[index] != words[index])
            return -1;
    return 0;
}

/* Arms the HBR hooks, or restores LG's code at their sites; the BRK handler and the resume
 * slots stay, so a CPU already past a BRK still resumes. */
static int earc_hbr_switch(int arm)
{
    const char *mismatch = arm ? earc_verify(&earc_hbr_part) : 0;
    int result;
    if (mismatch) {
        printk("\0013" EARC_NAME ": HBR refused; not the analysed code (%s)\n", mismatch);
        return -19;
    }
    if (arm && !earc_sites_hold(&earc_hbr_part, 0)) {
        printk("\0013" EARC_NAME ": HBR refused; a hook site is already patched\n");
        return -16;
    }
    if (arm && earc_fill_slots(&earc_hbr_part)) {
        printk("\0013" EARC_NAME ": HBR refused; resume slots not written\n");
        return -5;
    }
    result = earc_patch_sites(&earc_hbr_part, arm);
    if (earc_sites_hold(&earc_hbr_part, arm)) {
        earc_hbr_armed = (u32)arm;
        printk("\0016" EARC_NAME ": HBR hooks %s\n", arm ? "armed" : "removed");
        return 0;
    }
    if (arm)
        earc_patch_sites(&earc_hbr_part, 0);
    printk("\0013" EARC_NAME ": HBR text patch failed (%d)\n", result);
    return result ? result : -5;
}

/* Writes to an es_* parameter; the kernel's parameter lock serialises them. The hooks are
 * armed before the first value applies and removed after the last one is back to 0. */
static int earc_hbr_set(const char *text, const void *parameter)
{
    struct target_parameter parsed = *(const struct target_parameter *)parameter;
    u32 *knob = parsed.argument, value = 0;
    int result;
    if (!__atomic_load_n(&earc_loaded, __ATOMIC_ACQUIRE))
        return -16;
    parsed.argument = &value;
    result = param_set_uint(text, &parsed);
    if (!result && value && !earc_hbr_armed)
        result = earc_hbr_switch(1);
    if (result)
        return result;
    __atomic_store_n(knob, value, __ATOMIC_RELAXED);
    return earc_hbr_armed && !earc_hbr() ? earc_hbr_switch(0) : 0;
}

#ifdef EARC_TARGET_HDMI
static const struct earc_part
    earc_hdmi_part = {EARC_HDMI_FUNCTION, EARC_OPTICAL_FUNCTION, EARC_HDMI_HOOK, EARC_OPTICAL_HOOK},
    earc_optical_part = {EARC_OPTICAL_FUNCTION, EF_COUNT, EARC_OPTICAL_HOOK, EARC_HOOK_COUNT};

/* earc_hbr_switch for the hooks of hdmi.h and optical.h. */
static int earc_part_switch(const struct earc_part *part, int *armed, const char *name, int arm)
{
    const char *mismatch = arm ? earc_verify(part) : 0;
    int result = -19;
    if (!mismatch && (!arm || (earc_sites_hold(part, 0) && !earc_fill_slots(part)))) {
        result = earc_patch_sites(part, arm);
        if (earc_sites_hold(part, arm)) {
            *armed = arm;
            printk("\0016" EARC_NAME ": %s hooks %s\n", name, arm ? "armed" : "removed");
            return 0;
        }
        if (arm)
            earc_patch_sites(part, 0);
        result = result ? result : -5;
    }
    printk("\0013" EARC_NAME ": %s hooks not changed (%s, %d)\n", name, mismatch ? mismatch : "patch", result);
    return result;
}

static int earc_hdmi_switch(int arm)
{
    return earc_part_switch(&earc_hdmi_part, &hdmi_armed, "HDMI", arm);
}

static int earc_optical_switch(int arm)
{
    return earc_part_switch(&earc_optical_part, &optical_armed, "optical", arm);
}
#endif

int init_module(void)
{
    const char *mismatch = earc_verify(&earc_base);
    int result;
    if (mismatch) {
        printk("\0013" EARC_NAME ": refused; not the analysed code (%s)\n", mismatch);
        return -19;
    }
    if (!earc_sites_hold(&earc_base, 0)) {
        printk("\0013" EARC_NAME ": refused; a hook site is already patched\n");
        return -16;
    }
    if (earc_fill_slots(&earc_base)) {
        printk("\0013" EARC_NAME ": refused; resume slots not written\n");
        return -5;
    }
    lease_prepare(&__this_module, EARC_PLATFORM_FOPS_WRITE, EARC_PLATFORM_FOPS_OPEN, EARC_PLATFORM_FOPS_RELEASE);
    result = misc_register(&lease_device);
    if (result) {
        printk("\0013" EARC_NAME ": refused; /dev/earc_route unavailable (%d)\n", result);
        return result;
    }
    earc_platform_hook_register();
    result = earc_patch_sites(&earc_base, 1);
    if (earc_sites_hold(&earc_base, 1)) {
        printk("\0016" EARC_NAME ": armed; %u hooks, lease /dev/earc_route minor %d\n",
               earc_base.hooks, lease_device.minor);
        __atomic_store_n(&earc_loaded, 1, __ATOMIC_RELEASE);
        return 0;
    }
    if (earc_sites_hold(&earc_base, 0)) {
        earc_platform_hook_unregister();
        misc_deregister(&lease_device);
        printk("\0013" EARC_NAME ": refused; text patch failed (%d)\n", result);
        return result ? result : -5;
    }
    /* Partly patched: the BRK handler must stay, so stay loaded with the policy off. */
    __atomic_store_n(&earc_enabled, 0, __ATOMIC_RELAXED);
    printk("\0013" EARC_NAME ": partial patch (%d); staying loaded with enabled=0\n", result);
    return 0;
}

/* No exit function: the kernel then refuses rmmod (see the platform for why). */
EARC_THIS_MODULE(EARC_NAME, init_module, 0);
static const struct target_parameter_operations earc_hbr_operations = {0, earc_hbr_set, param_get_uint, 0};
#define EARC_PARAM_HBR(param_name, variable) \
    {param_name, &__this_module, &earc_hbr_operations, 0644, -1, 0, &variable}
#ifdef EARC_TARGET_HDMI
static const struct target_parameter_operations earc_hdmi_operations = {0, earc_hdmi_set, param_get_uint, 0};
static const struct target_parameter_operations earc_hdmi_optical_operations = {0, earc_hdmi_optical_set, param_get_uint, 0};
#endif
EARC_PARAM_TABLE = {
    EARC_PARAM_UINT("enabled", 0644, earc_enabled),
#ifdef EARC_TARGET_QUIET
    EARC_PARAM_UINT("es_connects", 0444, earc_es_connects),
#endif
    EARC_PARAM_HBR("es_out", earc_es_out),
    EARC_PARAM_HBR("es_ch", earc_es_ch),
    EARC_PARAM_HBR("es_rate", earc_es_rate),
#ifdef EARC_TARGET_QUIET
    EARC_PARAM_UINT("es_stock", 0444, earc_es_stock),
#endif
#ifdef EARC_TARGET_HDMI
    {"hdmi", &__this_module, &earc_hdmi_operations, 0644, -1, 0, &earc_hdmi},
    EARC_PARAM_UINT("hdmi_commands", 0444, earc_hdmi_commands),
    EARC_PARAM_UINT("hdmi_hold_ms", 0644, hdmi_hold_ms),
    EARC_PARAM_UINT("hdmi_hold_passed", 0444, hdmi_hold_passed),
    EARC_PARAM_UINT("hdmi_holds", 0444, hdmi_holds),
    {"hdmi_optical", &__this_module, &earc_hdmi_optical_operations, 0644, -1, 0, &earc_hdmi_optical},
    EARC_PARAM_UINT("hdmi_optical_again", 0444, hdmi_optical_again),
    EARC_PARAM_UINT("hdmi_optical_blocked", 0444, hdmi_optical_blocked),
    EARC_PARAM_UINT("hdmi_optical_empty", 0444, hdmi_optical_empty),
    EARC_PARAM_UINT("hdmi_optical_fed", 0444, hdmi_optical_fed),
    EARC_PARAM_UINT("hdmi_optical_ms", 0444, hdmi_optical_ms),
    EARC_PARAM_UINT("hdmi_optical_out", 0444, hdmi_optical_out),
    EARC_PARAM_UINT("hdmi_optical_packs", 0444, hdmi_optical_packs),
    EARC_PARAM_UINT("hdmi_optical_to", 0444, hdmi_optical_to),
    EARC_PARAM_UINT("hdmi_pcm_holds", 0444, hdmi_pcm_holds),
    EARC_PARAM_UINT("hdmi_restarts", 0444, earc_hdmi_restarts),
    EARC_PARAM_UINT("hdmi_route", 0444, earc_hdmi_route),
#endif
    EARC_PARAM_UINT("hits", 0444, earc_hits),
    EARC_PARAM_UINT("lease", 0444, app_route),
#ifdef EARC_TARGET_QUIET
    EARC_PARAM_UINT("main_connects", 0444, earc_main_connects),
    EARC_PARAM_UINT("main_skips", 0444, earc_main_skips),
#endif
    EARC_PARAM_UINT("mix_clears", 0444, earc_mix_clears),
    EARC_PARAM_UINT("overrides", 0444, earc_overrides),
#ifdef EARC_TARGET_QUIET
    EARC_PARAM_UINT("quiet", 0444, earc_quiet),
    EARC_PARAM_UINT("skips", 0444, earc_skips),
#endif
    EARC_PARAM_UINT("src_fixes", 0444, earc_src_fixes),
#ifdef EARC_TARGET_HOLD_WORD
    EARC_PARAM_UINT("word_holds", 0444, earc_word_holds),
#endif
};
EARC_MODINFO(, "");

#endif
