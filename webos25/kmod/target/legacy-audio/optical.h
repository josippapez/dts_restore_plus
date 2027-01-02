/* SPDX-License-Identifier: GPL-2.0-only */
/* DTS core from the HDMI input to a receiver on optical, while hdmi_optical is 1 (included by hdmi.h). LG's
 * service takes the stream for PCM (hdmi.h), so LG's optical connect would mix it and mark it as PCM: noise.
 * The hook there asks for LG's bypass instead, which LG uses for AC-3 on Pass Through: the input's raw data,
 * marked as compressed. LG connects its outputs when it starts a decoder. The thread asks for one more connect
 * when that came too early.
 * The bypass also needs the DSP to pack the input's data. For PCM it hands the input on as 32-bit samples, which
 * the optical output, set to compressed, reads as 16-bit words: nothing a receiver knows, so silence. A second
 * hook has LG set up its PCM decoder's input as it does for AC-3: 16-bit words, whatever is in them. A decoder
 * keeps that while it is open, so between DTS and PCM hdmi.h reports "no audio" until LG has closed it.
 * Only while LG's service has optical connected and not the TV's speakers, where DTS would be noise. */
#ifndef EARC_TARGET_LEGACY_AUDIO_OPTICAL_H
#define EARC_TARGET_LEGACY_AUDIO_OPTICAL_H

enum { OPTICAL_PCM = 1, OPTICAL_BYPASS = 5 };  /* LG's output type PCM; its encoded type for the bypass */
enum { CODEC_PCM = 1, CODEC_AC3 = 2 };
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
static u64 optical_packed;       /* LG's decoder last set up to pack the input's data, or 0 */
static u32 optical_changing;     /* LG's open decoder is set up for the other of DTS and PCM: it has to close */
/* For the report, which is often made when DTS has stopped. All since the module was loaded: */
static u32 hdmi_optical_packs;   /* decoders set up to pack the input's data */
static u32 hdmi_optical_ms;      /* how long optical played packed DTS */
static u32 hdmi_optical_fed;     /* LG's polls meanwhile with its driver letting the data through to the output */
static u32 hdmi_optical_blocked; /* and not: a few at each start */
static u32 hdmi_optical_empty;   /* "spdif: underflow" lines of the DSP meanwhile: nothing came in to send */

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

/* The main audio's decoder, while LG has it open on the input. */
static u64 optical_decoder(void)
{
    return hdmi_connected() ? *(const volatile u64 *)(earc_decoder_info + (*earc_main_index & 1) * 0x68) : 0;
}

static int optical_packing(void)
{
    u64 decoder = optical_decoder();
    return decoder && decoder == __atomic_load_n(&optical_packed, __ATOMIC_ACQUIRE);
}

/* LG sets up the HDMI input of a decoder, before it connects the outputs: as AC-3's for DTS, and as LG does in the
 * PCM branch this skips, +0x2134 (what its driver holds as the decoded format, and reports HDMI as PCM for). */
static void optical_pack(struct target_pt_regs *regs, u64 decoder, u32 leased)
{
    if ((u32)regs->regs[0] == CODEC_PCM && !leased && decoder == optical_decoder() && optical_live()) {
        regs->regs[0] = CODEC_AC3;
        *(volatile u32 *)(decoder + 0x2134) = 10;
        __atomic_store_n(&optical_packed, decoder, __ATOMIC_RELEASE);
        __atomic_add_fetch(&hdmi_optical_packs, 1, __ATOMIC_RELAXED);
        __atomic_add_fetch(&earc_overrides, 1, __ATOMIC_RELAXED);
    } else if (decoder == __atomic_load_n(&optical_packed, __ATOMIC_RELAXED))
        __atomic_store_n(&optical_packed, 0, __ATOMIC_RELEASE);
}

/* LG's service polled the input and would be told PCM, for PCM or for DTS core. Returns whether to tell it "no
 * audio" instead, so that it opens a new decoder: LG's is open and set up for the other one. Packed PCM would be
 * noise in LG's mixer, so that one is waited for; a decoder that stays open for DTS gets HDMI_LEAD_NS. */
static int optical_hold(u32 type, u32 route, u64 now)
{
    int packing = optical_packing(), wrong;
    if (type != HDMI_PCM && route != ROUTE_CORE) {
        if (type != HDMI_NO_AUDIO)
            __atomic_store_n(&optical_changing, 0, __ATOMIC_RELAXED);
        return 0;
    }
    wrong = optical_decoder() && packing != (route == ROUTE_CORE && !*earc_on);
    if (wrong && !__atomic_exchange_n(&optical_changing, 1, __ATOMIC_RELAXED))
        __atomic_store_n(&hdmi_run_ns, now, __ATOMIC_RELAXED);
    if (!__atomic_load_n(&optical_changing, __ATOMIC_RELAXED))
        return 0;
    if ((wrong && packing) || now - __atomic_load_n(&hdmi_run_ns, __ATOMIC_RELAXED) < HDMI_LEAD_NS)
        return 1;
    if (!wrong)
        __atomic_store_n(&optical_changing, 0, __ATOMIC_RELAXED);
    return 0;
}

/* Whether LG's driver lets the input through to the output: it has the DSP drop the decoder's branch (0x100) once
 * the output's renderer runs, and the output's (0x108) before. Only from LG's poll: ALSA's lock keeps the decoder. */
static void optical_note_feed(void)
{
    u64 decoder = optical_decoder();
    if (!optical_live() || !optical_packing())
        return;
    if (*(const volatile u32 *)(decoder + 0x21dc) == 0x100 && *(const volatile u32 *)(decoder + 0x21e0) == 1)
        __atomic_add_fetch(&hdmi_optical_fed, 1, __ATOMIC_RELAXED);
    else
        __atomic_add_fetch(&hdmi_optical_blocked, 1, __ATOMIC_RELAXED);
}

/* x[reg]: the output type LG connects for. A sound bar's optical is always PCM and uses this function too.
 * While a decoder still packs, its mixer would play noise: the bypass stays until LG has closed it. */
static void optical_connect(struct target_pt_regs *regs, u32 type, u32 leased)
{
    u32 raw = type > OPTICAL_PCM && !leased && optical_ready() && (optical_live() || (!*earc_on && optical_packing()));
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
    static u32 wanted, tries, wait, played;
    static u64 last;
    u32 want = 0, plays = 0;
    u64 device = *earc_optical_device, now = ktime_get_mono_fast_ns();
    hdmi_optical_to = !device ? OPTICAL_TO_NOTHING : device == *earc_mixer_device ? OPTICAL_TO_MIXER : OPTICAL_TO_RAW;
    if (!hdmi_connected())
        __atomic_store_n(&optical_refused, 0, __ATOMIC_RELAXED);
    if (optical_live()) {
        plays = __atomic_load_n(&optical_raw, __ATOMIC_ACQUIRE) && hdmi_optical_to == OPTICAL_TO_RAW && optical_packing();
        want = !plays;
    }
    if (plays && played)
        hdmi_optical_ms += (u32)((now - last) / HDMI_MS);
    else if (played)
        printk("\0016" EARC_NAME ": from HDMI: DTS to optical for %u ms in all, decoders %u, fed %u, blocked %u, empty %u\n",
               hdmi_optical_ms, hdmi_optical_packs, hdmi_optical_fed, hdmi_optical_blocked, hdmi_optical_empty);
    played = plays;
    last = now;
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
    else {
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
