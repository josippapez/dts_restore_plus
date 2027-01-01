/* SPDX-License-Identifier: GPL-2.0-only */
/* DTS core from the HDMI input to a receiver on optical, while hdmi_optical is 1 (included by hdmi.h). LG's
 * service takes the stream for PCM (hdmi.h), so LG's optical connect would mix it and mark it as PCM: noise.
 * The hook there asks for LG's bypass instead, which LG uses for AC-3 on Pass Through: the input's raw data,
 * marked as compressed. LG connects its outputs when it starts a decoder. The thread asks for one more connect
 * when that came too early, and when PCM follows DTS, which LG took for PCM and keeps the decoder for.
 * Only while LG's service has optical connected and not the TV's speakers, where DTS would be noise. */
#ifndef EARC_TARGET_LEGACY_AUDIO_OPTICAL_H
#define EARC_TARGET_LEGACY_AUDIO_OPTICAL_H

enum { OPTICAL_PCM = 1, OPTICAL_BYPASS = 5 };  /* LG's output type PCM; its encoded type for the bypass */
enum { OPTICAL_TO_NOTHING, OPTICAL_TO_MIXER, OPTICAL_TO_RAW };
/* In the upper half of the type the thread writes, which LG's handler ignores. */
#define OPTICAL_MARK 0x44545343UL

static u32 earc_hdmi_optical;
static u32 hdmi_optical_out;     /* the last optical connect: LG's output type * 10 + the encoded type it got */
static u32 hdmi_optical_to;      /* OPTICAL_TO_: what optical plays, seen by the thread */
static u32 hdmi_optical_again;   /* connects the thread asked for */
static u32 optical_open;         /* optical_ready's last answer, for the thread */
static u32 optical_raw;          /* the last optical connect got the bypass from the hook */
static u32 optical_refused;      /* optical did not get the raw data: DTS is LG's until the input is left */

/* Whether DTS may go to optical: LG's service has it connected, not set to PCM, and not the TV's speakers.
 * Only from an ALSA control, whose lock covers LG's list of connected outputs (1 speakers, 2 optical). */
static int optical_ready(void)
{
    const u64 *entry;
    u32 optical = 0, speakers = 0;
    if (!__atomic_load_n(&earc_hdmi_optical, __ATOMIC_ACQUIRE))
        return 0;
    for (entry = (const u64 *)*earc_connected; entry != earc_connected; entry = (const u64 *)*entry) {
        optical |= (u32)entry[2] == 2;
        speakers |= (u32)entry[2] == 1;
    }
    optical = optical && !speakers && *earc_optical_type > OPTICAL_PCM && !__atomic_load_n(&optical_refused, __ATOMIC_RELAXED);
    __atomic_store_n(&optical_open, optical, __ATOMIC_RELAXED);
    return (int)optical;
}

static int optical_usable(void)
{
    return __atomic_load_n(&earc_hdmi_optical, __ATOMIC_ACQUIRE) && __atomic_load_n(&optical_open, __ATOMIC_RELAXED);
}

static int optical_live(void)
{
    return !*earc_on && optical_usable() && hdmi_route_playing() == ROUTE_CORE;
}

/* x[reg]: the output type LG connects for. A sound bar's optical is always PCM and uses this function too. */
static void optical_connect(struct target_pt_regs *regs, u32 type, u32 leased)
{
    u32 raw = type > OPTICAL_PCM && !leased && optical_ready() && optical_live();
    if (raw) {
        regs->regs[0] = OPTICAL_BYPASS;
        __atomic_add_fetch(&earc_overrides, 1, __ATOMIC_RELAXED);
    }
    __atomic_store_n(&hdmi_optical_out, type * 10 + (u32)regs->regs[0], __ATOMIC_RELAXED);
    __atomic_store_n(&optical_raw, raw, __ATOMIC_RELEASE);
}

/* The thread's own write, known by its mark: the types LG holds stay, and LG connects as for a new one. */
static void optical_again(struct target_pt_regs *regs)
{
    if (regs->regs[19] >> 32 != OPTICAL_MARK)
        return;
    regs->regs[19] = (u32)regs->regs[1];
    regs->regs[20] = (u32)regs->regs[2];
    regs->regs[1] = ~regs->regs[1];
}

static struct hdmi_control optical_control = {.iface = 2, .name = "Sndout Spdif OutputType"};  /* the thread's */

/* Has LG connect its outputs again, as hdmi_write_word does with the eARC word. */
static void optical_write(void)
{
    void *file;
    if (!__atomic_load_n(&earc_enabled, __ATOMIC_RELAXED) || APP_ROUTE())
        return;
    file = filp_open("/dev/snd/controlC0", 2, 0);
    if ((u64)file >= (u64)-4095)
        return;
    if (hdmi_ioctl(file, 0, HDMI_CONTROL_READ, (unsigned long)&optical_control) >= 0) {
        optical_control.value[0] = OPTICAL_MARK << 32 | (u32)optical_control.value[0];
        if (hdmi_ioctl(file, 0, HDMI_CONTROL_WRITE, (unsigned long)&optical_control) >= 0)
            __atomic_add_fetch(&hdmi_optical_again, 1, __ATOMIC_RELAXED);
    }
    filp_close(file, 0);
}

/* Every 50 ms. LG's own connect gets 150 ms first, then three are asked for, 150 ms apart. */
static void optical_step(void)
{
    static u32 wanted, tries, wait;  /* wanted: 1 the raw data, 2 LG's own connect, 0 whatever there is */
    u32 raw = __atomic_load_n(&optical_raw, __ATOMIC_ACQUIRE), index = *earc_main_index, want = 0;
    u64 device = *earc_optical_device;
    hdmi_optical_to = !device ? OPTICAL_TO_NOTHING : device == *earc_mixer_device ? OPTICAL_TO_MIXER : OPTICAL_TO_RAW;
    if (!hdmi_connected())
        __atomic_store_n(&optical_refused, 0, __ATOMIC_RELAXED);
    if (optical_live())
        want = raw && hdmi_optical_to == OPTICAL_TO_RAW ? 0 : 1;
    else if (raw && index < 2 && optical_usable())
        /* Not on "no audio": a pause would connect twice. */
        want = (hdmi_connected() ? __atomic_load_n(&hdmi_last_type, __ATOMIC_RELAXED) == HDMI_PCM
                : *(const volatile u32 *)(earc_decoder_info + index * 0x68 + 20) != 0) ? 2 : 0;
    if (want != wanted) {
        wanted = want;
        tries = 0;
        wait = 3;
    }
    if (!want || tries > 3 || --wait)
        return;
    wait = 3;
    if (tries++ < 3)
        optical_write();
    else if (want == 1) {
        __atomic_store_n(&optical_refused, 1, __ATOMIC_RELAXED);
        printk("\0014" EARC_NAME ": from HDMI: optical did not get DTS, left to LG\n");
    }
}

static int optical_armed;
static int earc_optical_switch(int arm);

/* Writes to hdmi_optical, serialised by the kernel's parameter lock. */
static int earc_hdmi_optical_set(const char *text, const void *parameter)
{
    struct target_parameter parsed = *(const struct target_parameter *)parameter;
    u32 value = 0;
    int result;
    if (!__atomic_load_n(&earc_loaded, __ATOMIC_ACQUIRE))
        return -16;
    parsed.argument = &value;
    result = param_set_uint(text, &parsed);
    if (!result && value > 1)
        result = -22;
    if (!result && value && !optical_armed)
        result = earc_optical_switch(1);
    if (result)
        return result;
    __atomic_store_n(&optical_refused, 0, __ATOMIC_RELAXED);
    __atomic_store_n(&earc_hdmi_optical, value, __ATOMIC_RELEASE);
    if (value || !optical_armed)
        return 0;
    __atomic_store_n(&optical_raw, 0, __ATOMIC_RELAXED);
    return earc_optical_switch(0);
}

#endif
