/* SPDX-License-Identifier: GPL-2.0-only */
/* DTS from an HDMI input to eARC on webOS 6, while the parameter hdmi names the input (1 to 4), and with
 * hdmi_optical its DTS core to optical (optical.h).
 * LG's HDMI receiver recognises DTS, but its audio service has no route for it. So the hooks tell
 * LG's own code the type whose stock route moves the bytes unread:
 *   DTS-HD MA and DTS:X (192 kHz)  ->  0x3f8, raw HBR: LG's TrueHD passthrough
 *   DTS core (48 kHz)              ->  PCM, with the eARC word and transmitter set to compressed
 * Nothing is decoded and no byte of the stream changes. A thread then sets the eARC word LG's
 * service may leave at PCM, starts the two DSP modules LG leaves stopped for a type it did not
 * expect, and starts them again when the DSP logs that its eARC output stays empty. It never reads the
 * modules' status files: each read has the DSP print, and LG's driver waits for that without a limit.
 * Included by core/core.h. Hooks run in BRK context: saved registers, the hooked function's
 * stack and atomics only. */
#ifndef EARC_TARGET_LEGACY_AUDIO_HDMI_H
#define EARC_TARGET_LEGACY_AUDIO_HDMI_H

extern void *filp_open(const char *path, int flags, unsigned short mode);
extern int filp_close(void *file, void *owner);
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
/* The DSP logs "earc: underflow" at most every 2 s, and goes on while its output stays empty. */
#define HDMI_STARVED_NS (3000 * HDMI_MS)
#define HDMI_LOG_LENGTH 512

static u32 earc_hdmi, earc_hdmi_route, earc_hdmi_commands, earc_hdmi_restarts;
/* The newest reading's ticket << 32 | ROUTE_: readings come from several CPUs, and an older one
 * must not replace a newer one. */
static u64 hdmi_state, hdmi_run_ns;
static u32 hdmi_ticket, hdmi_hd_starts, hdmi_last_type, hdmi_reported, hdmi_reported_dts, hdmi_turned;
static u32 hdmi_word_due;
static u64 hdmi_underflow_ns;             /* the DSP's last underflow line with no feed line after it, or 0 */
static u32 hdmi_feeds, hdmi_starvations;  /* feed lines; underflow lines that followed another */
static u64 hdmi_lg_word;  /* 1 << 63 | ct << 1 | mo: what LG wrote, while its driver holds the route's word instead */
static void *hdmi_task;

/* The kernel's struct snd_ctl_elem_value, and its ioctls. */
struct hdmi_control {
    u32 numid, iface, device, subdevice;
    char name[44];
    u32 index;
    u64 indirect, value[128], unused[16];
};
_Static_assert(sizeof(struct hdmi_control) == 1224, "struct snd_ctl_elem_value");
#define HDMI_CONTROL_READ 0xc4c85512U
#define HDMI_CONTROL_WRITE 0xc4c85513U
static int (*hdmi_ioctl)(void *file, unsigned int fd, unsigned int command, unsigned long argument);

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

/* The route, while LG plays the input. When the TV leaves the input for an app, LG closes the decoder at once
 * but disconnects it only after it has written the app's eARC word. */
static u32 hdmi_route_playing(void)
{
    return hdmi_connected() && *(void *const volatile *)(earc_decoder_info + (*earc_main_index & 1) * 0x68)
        ? hdmi_route() : ROUTE_NONE;
}

/* The same, while its sound goes to eARC. */
static u32 hdmi_route_live(void)
{
    return *earc_on ? hdmi_route_playing() : ROUTE_NONE;
}

#include "optical.h"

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
 * or type ends the route before the output is connected. Without eARC (or optical, for DTS core), DTS is left
 * to LG: as PCM it would be noise on the TV's speakers. */
static void hdmi_info(u32 port, u32 *info, int poll)
{
    u32 type = info[1], dts = ROUTE_NONE, route, last, was, turned, ticket;
    u32 input = __atomic_load_n(&earc_hdmi, __ATOMIC_RELAXED);
    int connected = hdmi_connected(), optical = optical_ready() && !*earc_on, hold;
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
    route = connected && (*earc_on || (optical && dts == ROUTE_CORE)) ? dts : ROUTE_NONE;
    if (poll) {
        /* When the source left what it played before: no audio, then DTS, is one change. */
        last = __atomic_exchange_n(&hdmi_last_type, type, __ATOMIC_RELAXED);
        if ((type == HDMI_NO_AUDIO || type == HDMI_DTS_HD || type == HDMI_DTS)
            && last != HDMI_NO_AUDIO && last != HDMI_DTS_HD && !(last == HDMI_DTS && type == HDMI_DTS))
            __atomic_store_n(&hdmi_run_ns, now, __ATOMIC_RELAXED);
        /* DTS changes from the route to LG or back: eARC or optical went off or on. */
        was = __atomic_load_n(&hdmi_reported_dts, __ATOMIC_RELAXED);
        turned = dts && was && was != (route ? DTS_ROUTED : DTS_LG);
        if (__atomic_exchange_n(&hdmi_turned, turned, __ATOMIC_RELAXED) != turned && turned)
            __atomic_store_n(&hdmi_run_ns, now, __ATOMIC_RELAXED);
        if (route && route != hdmi_route() && __atomic_load_n(&hdmi_reported, __ATOMIC_RELAXED) == HDMI_PCM
            && !(route == ROUTE_CORE && was == DTS_ROUTED))
            turned = 1;
        hold = optical_hold(type, route, now);
        if (hold || (dts && !connected)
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
    if (poll)
        optical_note_feed();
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

static int hdmi_begins(const char *text, const char *with)
{
    while (*with && *text == *with) {
        text++;
        with++;
    }
    return !*with;
}

/* A line of the output DSP's log. "earc: underflow": its eARC output ran empty, "earc: feed": it is fed
 * again. One underflow is normal when a stream starts or stops, a second one soon after is a stall. */
static void hdmi_log(u32 core, const char *text)
{
    u64 now, last;
    u32 at;
    if (core != 3 || !text)
        return;
    for (at = 0; at < HDMI_LOG_LENGTH && text[at] && !hdmi_begins(text + at, "earc: "); at++)
        if (hdmi_begins(text + at, "spdif: underflow") && optical_live())
            __atomic_add_fetch(&hdmi_optical_empty, 1, __ATOMIC_RELAXED);
    if (at == HDMI_LOG_LENGTH || !text[at])
        return;
    text += at + 6;
    if (hdmi_begins(text, "feed")) {
        __atomic_store_n(&hdmi_underflow_ns, 0, __ATOMIC_RELAXED);
        __atomic_add_fetch(&hdmi_feeds, 1, __ATOMIC_RELEASE);
    } else if (hdmi_begins(text, "underflow")) {
        now = ktime_get_mono_fast_ns();
        last = __atomic_exchange_n(&hdmi_underflow_ns, now, __ATOMIC_RELAXED);
        if (last && now - last < HDMI_STARVED_NS)
            __atomic_add_fetch(&hdmi_starvations, 1, __ATOMIC_RELEASE);
    }
}

#include "hold.h"

static void hdmi_apply(const struct earc_hook *hook, struct target_pt_regs *regs, u32 leased)
{
    if (hook->action == EARC_HDMI_INFO) {
        hdmi_info((u32)regs->regs[hook->reg], (u32 *)(regs->sp + hook->a), (int)hook->value);
    } else if (hook->action == EARC_HDMI_LOG) {
        hdmi_log((u32)regs->regs[0], (const char *)regs->regs[2]);
    } else if (hook->action == EARC_HDMI_HOLD) {
        hold_apply(regs, (int)hook->value);
    } else if (hook->action == EARC_OPTICAL_CONNECT) {
        optical_connect(regs, (u32)regs->regs[hook->reg], leased);
    } else if (hook->action == EARC_OPTICAL_AGAIN) {
        optical_again(regs);
    } else if (hook->action == EARC_OPTICAL_PACK) {
        optical_pack(regs, regs->regs[hook->reg], leased);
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

/* The control that holds LG's eARC word. */
static struct hdmi_control hdmi_control = {.iface = 2, .name = "Sndout EARC Outputtype"};  /* the thread's */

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
#define HDMI_IN_COMMAND "/proc/aaudio/processors/dsp0/HDMI_IN_0/cmd"
static const char *const hdmi_feed_command[2] = {"/proc/aaudio/processors/dsp1/INCTRL_10/cmd",
                                                 "/proc/aaudio/processors/dsp1/INCTRL_11/cmd"};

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

/* Starts both modules: HDMI_IN_0 passes the input on (it drops the decoder's branch, not the
 * passthrough's), then the feed's rate, unmute and start. */
static void hdmi_start(u32 start)
{
    const char *feed = hdmi_feed_command[*earc_main_index & 1];
    if (hdmi_command(start, HDMI_IN_COMMAND, "0x43040008 1 0x100\n") && hdmi_command(start, feed, "0x52040004 192000\n")
        && hdmi_command(start, feed, "0x53030004 0\n"))
        hdmi_command(start, feed, "0x10010000\n");
}

/* data: hdmi_hd_starts when the hooks were armed, so a start before the thread first runs counts. */
static int hdmi_thread(void *data)
{
    u32 seen = (u32)(u64)data, start, route, live, due, was = ROUTE_NONE, was_live = ROUTE_NONE, wait = 0, rounds = 0;
    u32 fed = 0, starved = 0;
    u32 held = hdmi_holds + hdmi_pcm_holds, passed = hdmi_hold_passed;
    while (!kthread_should_stop()) {
        msleep_interruptible(50);
        /* The input was left or eARC went off: no reading may follow. */
        if (hdmi_route() && (!__atomic_load_n(&earc_enabled, __ATOMIC_RELAXED) || !hdmi_connected()
                             || (!*earc_on && !optical_usable())))
            hdmi_publish(__atomic_add_fetch(&hdmi_ticket, 1, __ATOMIC_RELAXED), ROUTE_NONE);
        start = __atomic_load_n(&hdmi_hd_starts, __ATOMIC_ACQUIRE);
        route = hdmi_route();
        live = hdmi_route_live();
        /* decoder_config's hook does not see the PCM decoder that DTS core gets, or PCM after it. */
        due = __atomic_exchange_n(&hdmi_word_due, 0, __ATOMIC_ACQ_REL);
        if (due || (live == ROUTE_CORE && was_live != ROUTE_CORE) || hdmi_word_over())
            hdmi_write_word();
        was_live = live;
        if (__atomic_load_n(&earc_hdmi_optical, __ATOMIC_ACQUIRE))
            optical_step();
        if (route != was)
            printk("\0016" EARC_NAME ": from HDMI: %s\n",
                   route == ROUTE_HD ? "DTS-HD" : route == ROUTE_CORE ? "DTS" : "no DTS");
        was = route;
        if (held != hdmi_holds + hdmi_pcm_holds || passed != hdmi_hold_passed) {
            held = hdmi_holds + hdmi_pcm_holds;
            passed = hdmi_hold_passed;
            printk("\0016" EARC_NAME ": from HDMI: format changes held %u, in PCM %u, passed on %u\n",
                   hdmi_holds, hdmi_pcm_holds, passed);
        }
        /* A new stream, or LG set up another decoder for it: 150 ms later its modules are connected. */
        if (start != seen || (due && route == ROUTE_HD)) {
            seen = start;
            rounds = 2;
            wait = 3;
        }
        if (live != ROUTE_HD || (wait && --wait))
            continue;
        if (rounds == 2) {
            fed = __atomic_load_n(&hdmi_feeds, __ATOMIC_ACQUIRE);
            starved = __atomic_load_n(&hdmi_starvations, __ATOMIC_ACQUIRE);
            hdmi_start(start);
            rounds = 1;
            wait = 5;
        } else if (rounds) {
            /* The DSP does not log every feed, and some starts do not take. */
            if (fed == __atomic_load_n(&hdmi_feeds, __ATOMIC_ACQUIRE))
                hdmi_start(start);
            rounds = 0;
        } else if (starved != __atomic_load_n(&hdmi_starvations, __ATOMIC_ACQUIRE)) {
            /* A player that reopens its output after a long pause leaves the feed stopped, with no
             * change at the receiver. While nothing comes in, this repeats with each line. */
            starved = __atomic_load_n(&hdmi_starvations, __ATOMIC_ACQUIRE);
            __atomic_add_fetch(&earc_hdmi_restarts, 1, __ATOMIC_RELAXED);
            hdmi_start(start);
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
    if (value != earc_hdmi) {
        hdmi_publish(__atomic_add_fetch(&hdmi_ticket, 1, __ATOMIC_RELAXED), ROUTE_NONE);
        hold_reset();
    }
    __atomic_store_n(&earc_hdmi, value, __ATOMIC_RELAXED);
    if (value)
        return 0;
    if (hdmi_task)
        kthread_stop(hdmi_task);
    hdmi_task = 0;
    return hdmi_armed ? earc_hdmi_switch(0) : 0;
}

#endif
