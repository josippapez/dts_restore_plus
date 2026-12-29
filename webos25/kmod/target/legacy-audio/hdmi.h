/* SPDX-License-Identifier: GPL-2.0-only */
/* DTS from an HDMI input to eARC on webOS 6, while the parameter hdmi names the input (1 to 4).
 * LG's HDMI receiver recognises DTS, but its audio service has no route for it. So the hooks tell
 * LG's own code the type whose stock route moves the bytes unread:
 *   DTS-HD MA and DTS:X (192 kHz)  ->  0x3f8, raw HBR: LG's TrueHD passthrough
 *   DTS core (48 kHz)              ->  PCM, with the eARC word and transmitter set to compressed
 * Nothing is decoded and no byte of the stream changes. A thread then sets the eARC word LG's
 * service may leave at PCM, starts the two DSP modules LG leaves stopped for a type it did not
 * expect, and starts them again after a stall.
 * Included by core/core.h. Hooks run in BRK context: saved registers, the hooked function's
 * stack and atomics only. */
#ifndef EARC_TARGET_LEGACY_AUDIO_HDMI_H
#define EARC_TARGET_LEGACY_AUDIO_HDMI_H

extern void *filp_open(const char *path, int flags, unsigned short mode);
extern int filp_close(void *file, void *owner);
extern int kernel_read(void *file, long long offset, char *to, unsigned long length);
extern long kernel_write(void *file, const char *from, unsigned long length, long long offset);
extern void *kthread_create_on_node(int (*run)(void *), void *data, int node, const char *name, ...);
extern int wake_up_process(void *task);
extern int kthread_stop(void *task);
extern _Bool kthread_should_stop(void);
extern unsigned long msleep_interruptible(unsigned int ms);
extern u64 ktime_get_mono_fast_ns(void);

/* LX_HDMI_AUDIO types. */
enum { HDMI_NO_AUDIO = 1, HDMI_PCM = 2, HDMI_DTS = 4, HDMI_DTS_HD = 202, HDMI_RAW_HBR = 0x3f8 };
enum { ROUTE_NONE, ROUTE_HD, ROUTE_CORE };
enum { DTS_LG = 1, DTS_ROUTED };  /* how the last DTS was reported */

#define HDMI_MS 1000000UL
/* LG's service reopens its decoder only after it has seen "no audio", so DTS right after PCM, or
 * when eARC goes on or off, is reported as that first. */
#define HDMI_LEAD_NS (450 * HDMI_MS)
#define HDMI_STALL_NS (500 * HDMI_MS)
#define HDMI_ROUNDS 15    /* 200 ms apart */
#define HDMI_RESTARTS 5   /* in a row, without the DSP input running in between */

static u32 earc_hdmi, earc_hdmi_route, earc_hdmi_commands, earc_hdmi_restarts;
/* The newest reading's ticket << 32 | ROUTE_: readings come from several CPUs, and an older one
 * must not replace a newer one. */
static u64 hdmi_state, hdmi_run_ns;
static u32 hdmi_ticket, hdmi_hd_starts, hdmi_last_type, hdmi_reported, hdmi_reported_dts, hdmi_turned;
static u32 hdmi_word_due;
static u64 hdmi_lg_word;  /* 1 << 63 | ct << 1 | mo: what LG wrote, while its driver holds the route's word instead */
static void *hdmi_task;

static u32 hdmi_route(void)
{
    return (u32)__atomic_load_n(&hdmi_state, __ATOMIC_ACQUIRE) & 3;
}

/* Whether LG's main audio decoder is connected to the input: LG's HDMI_PORT0 to 3 are 5 to 8, and
 * HDMI 1 is port 3. Leaving the input for an app or another input disconnects it. */
static int hdmi_connected(void)
{
    u32 input = __atomic_load_n(&earc_hdmi, __ATOMIC_RELAXED), index;
    if (!input)
        return 0;
    index = *earc_main_index;
    return index < 2 && *(const volatile u32 *)(earc_decoder_info + index * 0x68 + 20) == 9 - input;
}

/* The route, while the sound of the input goes to eARC. When the TV leaves the input for an app, LG closes
 * the decoder at once but disconnects it only after it has written the app's eARC word. */
static u32 hdmi_route_live(void)
{
    return hdmi_connected() && *(void *const volatile *)(earc_decoder_info + (*earc_main_index & 1) * 0x68) && *earc_on
        ? hdmi_route() : ROUTE_NONE;
}

static void hdmi_publish(u32 ticket, u32 route)
{
    u64 old = __atomic_load_n(&hdmi_state, __ATOMIC_ACQUIRE);
    do {
        if ((int)(ticket - (u32)(old >> 32)) <= 0)
            return;
    } while (!__atomic_compare_exchange_n(&hdmi_state, &old, (u64)ticket << 32 | route, 0, __ATOMIC_ACQ_REL,
                                          __ATOMIC_ACQUIRE));
    if (route == ROUTE_HD && ((u32)old & 3) != ROUTE_HD)
        __atomic_add_fetch(&hdmi_hd_starts, 1, __ATOMIC_RELEASE);
    __atomic_store_n(&earc_hdmi_route, route, __ATOMIC_RELAXED);
}

/* LG just read the receiver's audio info for a port: info[1] is the type, info[2] the rate.
 * poll: its service's poll of every port; otherwise it is setting up a decoder (not PCM's), so another port
 * or type ends the route before the output is connected. Without eARC, DTS is left to LG: as PCM it
 * would be noise on the TV's speakers. */
static void hdmi_info(u32 port, u32 *info, int poll)
{
    u32 type = info[1], dts = ROUTE_NONE, route, last, was, turned, ticket;
    u32 input = __atomic_load_n(&earc_hdmi, __ATOMIC_RELAXED);
    int connected = hdmi_connected();
    u64 now = ktime_get_mono_fast_ns();
    if (!input || port != 4 - input) {
        if (!poll)
            hdmi_publish(__atomic_add_fetch(&hdmi_ticket, 1, __ATOMIC_RELAXED), ROUTE_NONE);
        return;
    }
    ticket = __atomic_add_fetch(&hdmi_ticket, 1, __ATOMIC_RELAXED);
    if (type == HDMI_DTS_HD && info[2] == 192000)
        dts = ROUTE_HD;
    else if (type == HDMI_DTS && info[2] == 48000)
        dts = ROUTE_CORE;
    route = connected && *earc_on ? dts : ROUTE_NONE;
    if (poll) {
        /* When the source left what it played before: no audio, then DTS, is one change. */
        last = __atomic_exchange_n(&hdmi_last_type, type, __ATOMIC_RELAXED);
        if ((type == HDMI_NO_AUDIO || type == HDMI_DTS_HD || type == HDMI_DTS)
            && last != HDMI_NO_AUDIO && last != HDMI_DTS_HD && !(last == HDMI_DTS && type == HDMI_DTS))
            __atomic_store_n(&hdmi_run_ns, now, __ATOMIC_RELAXED);
        /* DTS changes from the route to LG or back: eARC went off or on. */
        was = __atomic_load_n(&hdmi_reported_dts, __ATOMIC_RELAXED);
        turned = dts && was && was != (route ? DTS_ROUTED : DTS_LG);
        if (__atomic_exchange_n(&hdmi_turned, turned, __ATOMIC_RELAXED) != turned && turned)
            __atomic_store_n(&hdmi_run_ns, now, __ATOMIC_RELAXED);
        if (route && route != hdmi_route() && __atomic_load_n(&hdmi_reported, __ATOMIC_RELAXED) == HDMI_PCM
            && !(route == ROUTE_CORE && was == DTS_ROUTED))
            turned = 1;
        if ((dts && !connected)
            || (turned && now - __atomic_load_n(&hdmi_run_ns, __ATOMIC_RELAXED) < HDMI_LEAD_NS)) {
            info[1] = HDMI_NO_AUDIO;
            route = ROUTE_NONE;
        }
    }
    if (route)
        info[1] = route == ROUTE_HD ? HDMI_RAW_HBR : HDMI_PCM;
    if (poll && info[1] != HDMI_NO_AUDIO) {
        __atomic_store_n(&hdmi_reported, info[1], __ATOMIC_RELAXED);
        __atomic_store_n(&hdmi_reported_dts, route ? DTS_ROUTED : dts ? DTS_LG : 0, __ATOMIC_RELAXED);
    }
    hdmi_publish(ticket, route);
    if (!poll && route)
        __atomic_store_n(&hdmi_word_due, 1, __ATOMIC_RELEASE);
}

/* LG's eARC word {st, ct, cn, sr, mo}: st 2 is passthrough, ct 1 PCM, 2 AC-3, 6 MAT; mo 1 would
 * re-encode LG's mixer instead of passing the input on. Changes it for the route; returns whether it did. */
static int hdmi_word(u64 *word)
{
    u32 route = word[0] == 2 ? hdmi_route_live() : ROUTE_NONE;
    if (route == ROUTE_HD && (word[1] == 1 || word[1] == 2 || (word[1] == 6 && word[4])))
        word[1] = 6;
    else if (route == ROUTE_CORE && (word[1] == 1 || (word[1] == 2 && word[4])))
        word[1] = 2;
    else
        return 0;
    word[4] = 0;
    return 1;
}

/* LG's handler is given a word. When the route changes it, LG's own is kept for the thread to put back. */
static void hdmi_word_given(u64 *word)
{
    u64 lg = 1UL << 63 | word[1] << 1 | (word[4] & 1);
    if (hdmi_word(word))
        __atomic_add_fetch(&earc_overrides, 1, __ATOMIC_RELAXED);
    else
        lg = 0;
    __atomic_store_n(&hdmi_lg_word, lg, __ATOMIC_RELEASE);
}

static void hdmi_apply(const struct earc_hook *hook, struct target_pt_regs *regs, u32 leased)
{
    if (hook->action == EARC_HDMI_INFO) {
        hdmi_info((u32)regs->regs[hook->reg], (u32 *)(regs->sp + hook->a), (int)hook->value);
    } else if (leased) {
        if (hook->function == EF_sndout_earc_output_type)
            __atomic_store_n(&hdmi_lg_word, 0, __ATOMIC_RELEASE);
        return;  /* an app's lease has eARC */
    } else if (hook->function == EF_sndout_earc_output_type) {
        if (regs->regs[1])
            hdmi_word_given((u64 *)(regs->regs[1] + 0x48));
    } else if (hook->action == EARC_HDMI_FORMAT && !(u32)regs->regs[hook->reg] && hdmi_route_live() == ROUTE_CORE) {
        regs->regs[hook->reg] = 1;
        __atomic_add_fetch(&earc_overrides, 1, __ATOMIC_RELAXED);
    }
}

/* The kernel's struct snd_ctl_elem_value and the control that holds LG's eARC word. */
static struct hdmi_control {
    u32 numid, iface, device, subdevice;
    char name[44];
    u32 index;
    u64 indirect, value[128], unused[16];
} hdmi_control = {.iface = 2, .name = "Sndout EARC Outputtype"};  /* the thread's */
_Static_assert(sizeof hdmi_control == 1224, "struct snd_ctl_elem_value");
#define HDMI_CONTROL_READ 0xc4c85512U
#define HDMI_CONTROL_WRITE 0xc4c85513U
static int (*hdmi_ioctl)(void *file, unsigned int fd, unsigned int command, unsigned long argument);

/* Whether the route's word is in the way: PCM comes in now, or the main decoder plays something else.
 * Not on "no audio": a pause would stop and start eARC. */
static int hdmi_word_over(void)
{
    u32 index = *earc_main_index, from;
    if (!__atomic_load_n(&hdmi_lg_word, __ATOMIC_ACQUIRE) || index > 1 || !*earc_on || hdmi_route_live())
        return 0;
    from = *(const volatile u32 *)(earc_decoder_info + index * 0x68 + 20);
    return hdmi_connected() ? __atomic_load_n(&hdmi_last_type, __ATOMIC_RELAXED) == HDMI_PCM : from != 0;
}

/* LG's service does not always write the eARC word when it opens a decoder for DTS, nor when PCM follows
 * DTS core, which it took for PCM. So give LG's handler LG's word again, as amixer would, under ALSA's
 * lock for LG's controls: the hook changes it for the route, or lets it through when that is over.
 * A kernel thread's addresses pass for user ones. */
static void hdmi_write_word(void)
{
    u64 lg, *word = hdmi_control.value, wanted[5];
    void *file;
    u32 index;
    if (!__atomic_load_n(&earc_enabled, __ATOMIC_RELAXED) || APP_ROUTE())
        return;
    file = filp_open("/dev/snd/controlC0", 2, 0);
    if ((u64)file >= (u64)-4095)
        return;
    if (hdmi_ioctl(file, 0, HDMI_CONTROL_READ, (unsigned long)&hdmi_control) >= 0) {
        u64 held_ct = word[1], held_mo = word[4];
        lg = __atomic_load_n(&hdmi_lg_word, __ATOMIC_ACQUIRE);
        if (lg && word[0] == 2 && !held_mo && (held_ct == 2 || held_ct == 6)) {
            word[1] = lg >> 1 & 0xff;
            word[4] = lg & 1;
        }
        for (index = 0; index < 5; index++)
            wanted[index] = word[index];
        hdmi_word(wanted);
        if (wanted[1] != held_ct || wanted[4] != held_mo)
            hdmi_ioctl(file, 0, HDMI_CONTROL_WRITE, (unsigned long)&hdmi_control);
        else if (!hdmi_route_live())
            __atomic_compare_exchange_n(&hdmi_lg_word, &lg, 0, 0, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED);
    }
    filp_close(file, 0);
}

/* The DSP modules, through LG's own /proc/aaudio: HDMI_IN_0 receives the input, INCTRL_10 or
 * INCTRL_11 feeds it to the output: for LG's decoder 0 or 1. LG plays HDMI on 1, but on 0 after a change from
 * another HDMI input. */
#define HDMI_IN_STATUS "/proc/aaudio/module/HDMI_IN_0/status"
#define HDMI_IN_COMMAND "/proc/aaudio/processors/dsp0/HDMI_IN_0/cmd"
static const char *const hdmi_feed_status[2] = {"/proc/aaudio/module/INCTRL_10/status", "/proc/aaudio/module/INCTRL_11/status"};
static const char *const hdmi_feed_command[2] = {"/proc/aaudio/processors/dsp1/INCTRL_10/cmd",
                                                 "/proc/aaudio/processors/dsp1/INCTRL_11/cmd"};

static char hdmi_text[4096];  /* the thread's */

static int hdmi_status(const char *path)
{
    void *file = filp_open(path, 0, 0);
    int length, used = 0;
    hdmi_text[0] = 0;
    if ((u64)file >= (u64)-4095)
        return 0;
    while (used < (int)sizeof hdmi_text - 1
           && (length = kernel_read(file, used, hdmi_text + used, sizeof hdmi_text - 1 - (unsigned long)used)) > 0)
        used += length;
    filp_close(file, 0);
    hdmi_text[used] = 0;
    return used > 0;
}

/* The number on the first line "= name   : number" (decimal or 0x), or -1. */
static long hdmi_field(const char *name)
{
    const char *line = hdmi_text, *at, *want;
    for (; *line; line += *line != 0) {
        if (line[0] == '=' && line[1] == ' ') {
            for (at = line + 2, want = name; *want && *at == *want; at++)
                want++;
            while (*at == ' ')
                at++;
            if (!*want && *at == ':') {
                long value = 0, digit, base = 10, digits = 0;
                do at++; while (*at == ' ');
                if (at[0] == '0' && at[1] == 'x') {
                    base = 16;
                    at += 2;
                }
                for (;; at++, digits++) {
                    digit = *at >= '0' && *at <= '9' ? *at - '0' : (*at | 32) >= 'a' && (*at | 32) <= 'f' ? (*at | 32) - 'a' + 10 : 16;
                    if (digit >= base)
                        return digits ? value : -1;
                    value = value * base + digit;
                }
            }
        }
        while (*line && *line != '\n')
            line++;
    }
    return -1;
}

/* Sends one command, unless the DTS-HD start it is for is over. */
static int hdmi_command(u32 start, const char *path, const char *command)
{
    unsigned long length = 0;
    long written;
    void *file;
    if (!__atomic_load_n(&earc_enabled, __ATOMIC_RELAXED) || APP_ROUTE() || hdmi_route_live() != ROUTE_HD
        || __atomic_load_n(&hdmi_hd_starts, __ATOMIC_ACQUIRE) != start)
        return 0;
    file = filp_open(path, 1, 0);
    if ((u64)file >= (u64)-4095)
        return 0;
    while (command[length])
        length++;
    written = kernel_write(file, command, length, 0);
    filp_close(file, 0);
    if (written != (long)length)
        return 0;
    __atomic_add_fetch(&earc_hdmi_commands, 1, __ATOMIC_RELAXED);
    return 1;
}

/* Starts whichever of the two modules does not run. Returns 1 when both already did. */
static int hdmi_round(u32 start)
{
    long state, drop, mute;
    int running = 0;
    u32 feed = *earc_main_index & 1;
    if (hdmi_status(HDMI_IN_STATUS)) {
        state = hdmi_field("State");
        drop = hdmi_field("Data drop flag");
        if (state == 2 && hdmi_field("Hdmi Port No.") == 4 - (long)__atomic_load_n(&earc_hdmi, __ATOMIC_RELAXED)) {
            if (drop == 2)  /* 2: the passthrough branch is dropped, 1: the decoder's */
                hdmi_command(start, HDMI_IN_COMMAND, "0x43040008 1 0x100\n");
            running = drop == 1;
        }
    }
    if (!hdmi_status(hdmi_feed_status[feed]) || hdmi_field("input steam type") != 0x100)
        return 0;
    state = hdmi_field("Module State");
    mute = hdmi_field("Mute");
    if (state == 2 && !mute)
        return running;
    if (state == 2 && mute == 1)
        hdmi_command(start, hdmi_feed_command[feed], "0x53030004 0\n");
    else if ((state == 1 || state == 3) && hdmi_command(start, hdmi_feed_command[feed], "0x52040004 192000\n")
             && hdmi_command(start, hdmi_feed_command[feed], "0x53030004 0\n"))
        hdmi_command(start, hdmi_feed_command[feed], "0x10010000\n");
    return 0;
}

struct hdmi_stall { u64 since; long bytes; u32 tries; };

/* A player that reopens its output after a long pause leaves INCTRL stopped, with no change
 * at the receiver. Returns 1 when it has been stopped for a while with DTS-HD coming in. */
static int hdmi_stalled(struct hdmi_stall *stall)
{
    long bytes;
    int stopped;
    u32 feed = *earc_main_index & 1;
    u64 now = ktime_get_mono_fast_ns();
    if (!hdmi_status(hdmi_feed_status[feed]) || hdmi_field("input steam type") != 0x100) {
        stall->since = 0;
        return 0;
    }
    stopped = hdmi_field("Module State") != 2 || hdmi_field("Mute") == 1;
    bytes = hdmi_field("inbyte/outbyte");
    if (!hdmi_status(HDMI_IN_STATUS))
        return 0;
    stopped |= hdmi_field("Data drop flag") == 2;
    if (!stopped) {
        if (bytes >= 0 && stall->bytes >= 0 && bytes != stall->bytes)
            stall->tries = 0;
        stall->bytes = bytes;
        stall->since = 0;
        return 0;
    }
    if (!stall->since)
        stall->since = now;
    if (now - stall->since < HDMI_STALL_NS || stall->tries >= HDMI_RESTARTS || hdmi_field("ES data type") <= 0
        || hdmi_field("Check data type") != 1)
        return 0;
    stall->tries++;
    stall->since = 0;
    return 1;
}

/* data: hdmi_hd_starts when the hooks were armed, so a start before the thread first runs counts. */
static int hdmi_thread(void *data)
{
    struct hdmi_stall stall = {0, -1, 0};
    u32 seen = (u32)(u64)data, start, route, live, was = ROUTE_NONE, was_live = ROUTE_NONE, wait = 0, rounds = 0;
    while (!kthread_should_stop()) {
        msleep_interruptible(50);
        /* The input was left or eARC went off: no reading may follow. */
        if (hdmi_route() && (!__atomic_load_n(&earc_enabled, __ATOMIC_RELAXED) || !hdmi_connected() || !*earc_on))
            hdmi_publish(__atomic_add_fetch(&hdmi_ticket, 1, __ATOMIC_RELAXED), ROUTE_NONE);
        start = __atomic_load_n(&hdmi_hd_starts, __ATOMIC_ACQUIRE);
        route = hdmi_route();
        live = hdmi_route_live();
        /* decoder_config's hook does not see the PCM decoder that DTS core gets, or PCM after it. */
        if (__atomic_exchange_n(&hdmi_word_due, 0, __ATOMIC_ACQ_REL) || (live == ROUTE_CORE && was_live != ROUTE_CORE) || hdmi_word_over())
            hdmi_write_word();
        was_live = live;
        if (route != was)
            printk("\0016" EARC_NAME ": from HDMI: %s\n",
                   route == ROUTE_HD ? "DTS-HD" : route == ROUTE_CORE ? "DTS" : "no DTS");
        was = route;
        if (start != seen) {
            seen = start;
            stall = (struct hdmi_stall){0, -1, 0};
            rounds = HDMI_ROUNDS;
            wait = 3;
        }
        if (live != ROUTE_HD || (wait && --wait))
            continue;
        if (rounds) {
            rounds = hdmi_round(start) ? 0 : rounds - 1;
            wait = 4;
        } else {
            wait = 5;
            if (hdmi_stalled(&stall)) {
                __atomic_add_fetch(&earc_hdmi_restarts, 1, __ATOMIC_RELAXED);
                rounds = HDMI_ROUNDS;
                wait = 1;
            }
        }
    }
    return 0;
}

static int hdmi_armed;
static int earc_hdmi_switch(int arm);

/* Writes to hdmi, serialised by the kernel's parameter lock: the hooks and the thread exist only
 * while it names an input. */
static int earc_hdmi_set(const char *text, const void *parameter)
{
    struct target_parameter parsed = *(const struct target_parameter *)parameter;
    u32 value = 0;
    int result;
    if (!__atomic_load_n(&earc_loaded, __ATOMIC_ACQUIRE))
        return -16;
    parsed.argument = &value;
    result = param_set_uint(text, &parsed);
    if (!result && value > 4)
        result = -22;
    if (!result && value && !hdmi_ioctl) {
        hdmi_ioctl = (int (*)(void *, unsigned int, unsigned int, unsigned long))kallsyms_lookup_name("do_vfs_ioctl");
        if (!hdmi_ioctl)
            result = -19;
    }
    if (!result && value && !hdmi_armed)
        result = earc_hdmi_switch(1);
    if (!result && value && !hdmi_task) {
        void *task = kthread_create_on_node(hdmi_thread, (void *)(u64)hdmi_hd_starts, -1, "earc_hdmi");
        if ((u64)task >= (u64)-4095) {
            earc_hdmi_switch(0);
            return (int)(long)task;
        }
        hdmi_task = task;
        wake_up_process(task);
    }
    if (result)
        return result;
    if (value != earc_hdmi)
        hdmi_publish(__atomic_add_fetch(&hdmi_ticket, 1, __ATOMIC_RELAXED), ROUTE_NONE);
    __atomic_store_n(&earc_hdmi, value, __ATOMIC_RELAXED);
    if (value)
        return 0;
    if (hdmi_task)
        kthread_stop(hdmi_task);
    hdmi_task = 0;
    return hdmi_armed ? earc_hdmi_switch(0) : 0;
}

#endif
