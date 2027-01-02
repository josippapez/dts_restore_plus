/* harness.c's tests of target/legacy-audio/hdmi.h: LG's own AudioMode read, eARC word handler and
 * the hooked sites, with a fake receiver under them and a fake /proc/aaudio for the DSP. */
extern void *proc_mkdir(const char *, void *);
extern void *proc_create_data(const char *, unsigned short, void *, const void *, void *);
extern int decoder_hdmi_audiomode_get(void *, void *);
extern volatile u32 __logm_fd_alsa_dec;
extern int snd_card_new(void *, int, const char *, void *, int, void **), snd_card_register(void *);
extern void *snd_ctl_new1(const void *, void *);
extern int snd_ctl_add(void *, void *);
extern const u8 sndout_controls[];
extern int sndout_earc_output_type_get(void *, void *);
extern void aud_log_default(u32, u32, const char *);
extern volatile u32 __logm_fd_aud_imc;
extern int decoder_config(void), MIXED_IP_AUDIO_SetEarcOutputFormat(u32, u32);

enum { NO_AUDIO = 1, PCM = 2, AC3 = 3, DTS = 4, MAT = 16, DTS_HD = 202, RAW_HBR = 0x3f8 };
/* What LG's service gets for them. */
enum { MODE_PCM = 1, MODE_AC3 = 0x10, MODE_MAT = 0x15, MODE_DTS = 0x30, MODE_NONE = 0x41 };

static struct { u32 type, rate; } hdmi_in[4];

/* KDRV_HDMI21_HAL_Rx_GetAudioInfo. */
int harness_audio_info(u32 port, u32 *info)
{
    info[0] = port;
    info[1] = hdmi_in[port & 3].type;
    info[2] = hdmi_in[port & 3].rate;
    return 0;
}

static u32 mode(u32 port)
{
    u64 kcontrol[24] = {0}, value[24] = {0};
    kcontrol[15] = port;
    decoder_hdmi_audiomode_get(kcontrol, value);
    return (u32)value[9];
}

/* LG's own connect of a decoder to an input, as its service calls it: HDMI port 0 to 3 is 5 to 8,
 * 0 disconnects. The decoder and renderer it writes the input to are fakes. */
extern int decoder_connect(void *, void *), decoder_disconnect(void *, void *);
extern volatile u8 decoder_info[], renderer_info[];
extern void *__get_free_pages(u32, u32);
static u32 *decoders[2];  /* 0x2200 bytes each */

static void connect(u32 index, u32 from)
{
    static u64 renderer[8];
    u64 value[24] = {0};
    volatile u32 *info = (volatile u32 *)(decoder_info + index * 0x68);
    value[9] = index;
    value[10] = from;
    *(volatile u64 *)info = (u64)decoders[index];
    *(volatile u64 *)(renderer_info + index * 16) = (u64)renderer;
    info[2] = 1;  /* open */
    if (info[5])
        decoder_disconnect((void *)0, value);
    if (from)
        decoder_connect((void *)0, value);
    check(info[5] == from, "LG's decoder connected");
}

/* As decoder_stop and decoder_start leave LG's decoder: closed, still connected; open again. */
static void decoder_open_is(u32 index, int open)
{
    *(volatile u64 *)(decoder_info + index * 0x68) = open ? (u64)decoders[index] : 0;
}

static void input(u32 port, u32 type, u32 rate)
{
    hdmi_in[port].type = type;
    hdmi_in[port].rate = rate;
}

/* LG's service polls every 50 ms. The last answer; *held: polls answered "no audio" before it. */
static u32 poll(u32 port, u32 ms, u32 *held)
{
    u32 answer = 0, count = 0;
    for (; ms; ms -= 50) {
        answer = mode(port);
        count += answer == MODE_NONE;
        msleep(50);
    }
    if (held)
        *held = count;
    return answer;
}

/* Runs one hooked instruction with x28 and a stack frame, as decoder_config reaches it; the next
 * one branches back here. */
extern void harness_site(u64 site, u64 x28, u64 *frame);
extern u8 harness_site_return[];
__asm__(".pushsection .text\n.balign 4\n.global harness_site\nharness_site:\n"
        "stp x29, x30, [sp, #-48]!\nstp x28, x2, [sp, #16]\nsub sp, sp, #0x200\n"
        "mov x3, #0\n1: ldr x4, [x2, x3]\nstr x4, [sp, x3]\nadd x3, x3, #8\ncmp x3, #0x200\nb.ne 1b\n"
        "mov x28, x1\nbr x0\n"
        ".global harness_site_return\nharness_site_return:\n"
        "ldr x2, [sp, #0x218]\nmov x3, #0\n2: ldr x4, [sp, x3]\nstr x4, [x2, x3]\nadd x3, x3, #8\n"
        "cmp x3, #0x200\nb.ne 2b\nadd sp, sp, #0x200\nldr x28, [sp, #16]\nldp x29, x30, [sp], #48\nret\n.popsection\n");

static void patch(void *address, const u32 *words, u32 count)
{
    void *addresses[2] = {address, (u32 *)address + 1};
    get_online_cpus();
    aarch64_insn_patch_text(addresses, (u32 *)words, (int)count);
    put_online_cpus();
}

#define HDMI_READ_SITE ((u32 *)decoder_hdmi_audiomode_get + 0x40 / 4)
#define HDMI_DECODER_SITE ((u32 *)decoder_config + 0x638 / 4)
#define HDMI_FORMAT_SITE ((u32 *)MIXED_IP_AUDIO_SetEarcOutputFormat)

/* The type LG's decoder_config goes on with. */
static u32 decoder_type(u32 port, u32 type, u32 rate)
{
    u64 frame[0x200 / 8] = {0};
    u32 *info = (u32 *)((u8 *)frame + 0x128);
    info[0] = 0xdead;  /* not the port: LG's call leaves another value there */
    info[1] = type;
    info[2] = rate;
    harness_site((u64)HDMI_DECODER_SITE, port, frame);
    return info[1];
}

/* The format LG's transmitter setup goes on with (hdmi_tests makes it return there). */
static u32 format(u32 requested)
{
    return (u32)MIXED_IP_AUDIO_SetEarcOutputFormat(requested, 48000);
}

/* LG's handler given st, ct, mo; what it goes on with, as ct * 2 + mo. */
static u32 earc_word(u32 st, u32 ct, u32 mo)
{
    u64 request[24] = {0};
    request[9] = st; request[10] = ct; request[13] = mo;
    sndout_earc_output_type((void *)0, request);
    return (u32)(request[10] * 2 + request[13]);
}

/* LG's own eARC and optical controls on an ALSA card, for the module's thread to write. */
static void control_setup(void)
{
    static const char *const names[] = {"Sndout EARC Outputtype", "Sndout Spdif OutputType"};
    void *card = 0;
    u32 index, name, at, found = 0;
    check(snd_card_new(0, 0, "harness", 0, 0, &card) == 0, "ALSA card");
    for (index = 0; index < 40 && found < 2; index++) {
        const u8 *control = sndout_controls + index * 0x50;  /* struct snd_kcontrol_new, its name at 0x10 */
        const char *text = *(const char *const *)(control + 0x10);
        if (!text)
            break;
        for (name = 0; name < 2; name++) {
            for (at = 0; names[name][at] && text[at] == names[name][at]; at++)
                ;
            if (!names[name][at] && !text[at])
                found += snd_ctl_add(card, snd_ctl_new1(control, 0)) == 0;
        }
    }
    check(found == 2 && snd_card_register(card) == 0, "LG's eARC and optical controls");
}

/* The word LG's driver holds, as ct * 2 + mo. */
static u32 earc_held(void)
{
    u64 value[24] = {0};
    sndout_earc_output_type_get((void *)0, value);
    return (u32)(value[10] * 2 + value[13]);
}

/* The DSP modules: state 2 runs, drop 2 discards the passthrough. INCTRL_10 and INCTRL_11 belong to LG's
 * decoders 0 and 1. dead: how many starts do not take. */
static volatile struct { u32 drop; } hdmi_module;
static volatile struct { u32 state, mute, rate, dead; } inctrls[2];
#define inctrl inctrls[_gMainAudioIndex & 1]
static u32 dsp_errors, status_reads, dsp_quiet;  /* quiet: a start that takes is not logged */
static volatile u32 earc_off_at_command;  /* eARC goes off while a start's first command is being written */

/* Lines as the output's DSP logs them, through LG's own function. */
static void dsp_underflow(u32 core)
{
    aud_log_default(core, 1, "irq_out  0x604b4978 NOT                 do_underflow. 377: (ignored:2988)      earc: underflow..");
}

static void dsp_feed(void)
{
    aud_log_default(3, 1, "irq_out  0x604b4978 NOT           handle_output_data. 532: (ignored:  0)      earc: feed..");
}

/* Each read of a status file has the real DSP print: the module must not read any. */
static long status_read(void *file, char *to, u64 length, long long *position)
{
    (void)file; (void)to; (void)length; (void)position;
    status_reads++;
    return 0;
}

static int is(const char *text, u64 length, const char *expected)
{
    u64 index;
    for (index = 0; index < length && expected[index]; index++)
        if (text[index] != expected[index])
            return 0;
    return index == length && !expected[index];
}

static long hdmi_command_write(void *file, const char *text, u64 length, long long *position)
{
    (void)file; (void)position;
    if (earc_off_at_command)
        earc_off_at_command = _gSndOutEarcOnOff = 0;
    if (is(text, length, "0x43040008 1 0x100\n"))
        hdmi_module.drop = 1;
    else
        dsp_errors++;
    return (long)length;
}

static long inctrl_command_write(u32 index, const char *text, u64 length)
{
    volatile typeof(inctrls[0]) *feed = &inctrls[index];
    if (is(text, length, "0x52040004 192000\n"))
        feed->rate = 192000;
    else if (is(text, length, "0x53030004 0\n"))
        feed->mute = 0;
    else if (is(text, length, "0x10010000\n")) {
        if (feed->dead)
            feed->dead--;
        else
            feed->state = 2;
        if (feed->state == 2 && !feed->mute && feed->rate == 192000 && hdmi_module.drop == 1 && !dsp_quiet)
            dsp_feed();
    } else
        dsp_errors++;
    return (long)length;
}

static long inctrl_10_command_write(void *file, const char *text, u64 length, long long *position)
{
    (void)file; (void)position;
    return inctrl_command_write(0, text, length);
}

static long inctrl_11_command_write(void *file, const char *text, u64 length, long long *position)
{
    (void)file; (void)position;
    return inctrl_command_write(1, text, length);
}

/* struct file_operations on 4.4: read at 0x10, write at 0x18. */
static u64 dsp_operations[6][0x100 / 8];

static void dsp_setup(void)
{
    static const char *const directories[] = {"aaudio", "aaudio/module", "aaudio/module/HDMI_IN_0", "aaudio/module/INCTRL_10", "aaudio/module/INCTRL_11",
        "aaudio/processors", "aaudio/processors/dsp0", "aaudio/processors/dsp1", "aaudio/processors/dsp0/HDMI_IN_0",
        "aaudio/processors/dsp1/INCTRL_10", "aaudio/processors/dsp1/INCTRL_11"};
    u32 index;
    for (index = 0; index < sizeof directories / sizeof directories[0]; index++)
        check(proc_mkdir(directories[index], 0) != 0, directories[index]);
    dsp_operations[0][2] = (u64)status_read;
    dsp_operations[1][2] = (u64)status_read;
    dsp_operations[2][2] = (u64)status_read;
    dsp_operations[3][3] = (u64)hdmi_command_write;
    dsp_operations[4][3] = (u64)inctrl_10_command_write;
    dsp_operations[5][3] = (u64)inctrl_11_command_write;
    check(proc_create_data("aaudio/module/HDMI_IN_0/status", 0444, 0, dsp_operations[0], 0)
          && proc_create_data("aaudio/module/INCTRL_10/status", 0444, 0, dsp_operations[1], 0)
          && proc_create_data("aaudio/module/INCTRL_11/status", 0444, 0, dsp_operations[2], 0)
          && proc_create_data("aaudio/processors/dsp0/HDMI_IN_0/cmd", 0644, 0, dsp_operations[3], 0)
          && proc_create_data("aaudio/processors/dsp1/INCTRL_10/cmd", 0644, 0, dsp_operations[4], 0)
          && proc_create_data("aaudio/processors/dsp1/INCTRL_11/cmd", 0644, 0, dsp_operations[5], 0), "fake /proc/aaudio");
    sys_mkdir("/proc", 0755);
    check(sys_mount("proc", "/proc", "proc", 0, 0) == 0, "mount proc");
}

/* The DSP as LG leaves it for an HBR input it did not expect. */
static void dsp_stopped(void)
{
    hdmi_module.drop = 2;
    for (u32 index = 0; index < 2; index++) {
        inctrls[index].state = inctrls[index].mute = 1;
        inctrls[index].rate = 48000; inctrls[index].dead = 0;
    }
}

static int dsp_runs(void)
{
    return hdmi_module.drop == 1 && inctrl.state == 2 && !inctrl.mute && inctrl.rate == 192000;
}

static int hdmi_sites_are(int brk)
{
    return *(volatile u32 *)HDMI_READ_SITE == (brk ? 0xd4298620 : 0xb9409fe1)
        && *(volatile u32 *)HDMI_DECODER_SITE == (brk ? 0xd4298620 : 0xb94133e2)
        && *(volatile u32 *)HDMI_FORMAT_SITE == (brk ? 0xd4298620 : 0xa9be7bfd)
        && *(volatile u32 *)aud_log_default == (brk ? 0xd4298620 : 0xd10143ff);
}

static void hdmi_stock_tests(void)
{
    input(3, DTS_HD, 192000);
    check(hdmi_sites_are(0) && param("hdmi_route") == 0 && mode(3) == MODE_DTS, "HDMI off: DTS-HD is LG's DTS");
    input(3, DTS, 48000);
    check(mode(3) == MODE_DTS && earc_word(2, 1, 1) == 3 && format(0) == 0, "HDMI off: DTS is LG's DTS");
}

static int hdmi_stress_worker(void *argument)
{
    u32 port = (u32)(u64)argument, answer;
    while (!kthread_should_stop()) {
        for (u32 index = 0; index < 64; index++) {
            answer = mode(port);
            stress_expect(port == 3 ? answer == MODE_DTS || answer == MODE_MAT || answer == MODE_NONE : answer == MODE_AC3);
            stress_expect(earc_word(9, 1, 1) == 3);
            dsp_feed();
            __atomic_add_fetch(&stress_calls, 1, __ATOMIC_RELAXED);
        }
        msleep(1);
    }
    return 0;
}

static void hdmi_stress_test(void)
{
    void *workers[3];
    u32 index;
    stress_calls = stress_errors = 0;
    input(3, DTS_HD, 192000);
    input(1, AC3, 48000);
    for (index = 0; index < 3; index++) {
        workers[index] = kthread_create_on_node(hdmi_stress_worker, (void *)(u64)(index == 2 ? 1 : 3), -1, "hdmi-stress");
        wake_up_process(workers[index]);
    }
    for (index = 0; index < 20; index++) {
        check(set_param("hdmi", index & 1 ? "0" : "1") == 1, "HDMI toggled");
        msleep(20);
    }
    for (index = 0; index < 3; index++)
        kthread_stop(workers[index]);
    printk("\0016LEGACY_AUDIO: HDMI stress calls=%u errors=%u\n", stress_calls, stress_errors);
    check(stress_calls > 1000 && !stress_errors && hdmi_sites_are(0), "concurrent HDMI reads across arming and removal");
}

/* The word LG's driver is left with. LG's service sees PCM for DTS core, so it has nothing to write when
 * PCM follows: the module has to put LG's word back. From DTS on decoder 1. */
static void hdmi_word_tests(void)
{
    u32 overrides, held;
    input(3, PCM, 48000);
    poll(3, 150, 0);
    earc_word(2, 1, 1);
    check(earc_held() == 3 && format(0) == 0, "PCM with LG's mix flag set");
    input(3, DTS, 48000);
    check(poll(3, 600, 0) == MODE_PCM && earc_held() == 4, "DTS: the mix flag is cleared");
    overrides = param("overrides");
    check(earc_word(2, 1, 1) == 4 && earc_word(2, 2, 1) == 4 && param("overrides") - overrides == 2, "DTS: the mix flag is cleared, AC-3's word too");
    check(earc_word(2, 2, 0) == 4 && param("overrides") - overrides == 2, "DTS: its own word is left alone");
    earc_word(2, 1, 1);
    overrides = param("overrides");
    input(3, NO_AUDIO, 0);
    poll(3, 300, 0);
    check(param("hdmi_route") == 0 && earc_held() == 4 && param("overrides") == overrides, "DTS paused: the word stays, or eARC would start again");
    input(3, DTS, 48000);
    check(poll(3, 300, &held) == MODE_PCM && !held && earc_held() == 4, "DTS goes on");
    input(3, PCM, 48000);
    check(poll(3, 150, 0) == MODE_PCM && earc_held() == 3 && format(0) == 0, "DTS to PCM: LG's word is back, mix flag included");
    input(3, DTS, 48000);
    poll(3, 600, 0);
    input(3, NO_AUDIO, 0);
    poll(3, 150, 0);
    input(3, PCM, 48000);
    poll(3, 150, 0);
    check(earc_held() == 3, "DTS, no audio, PCM: LG's word is back");
    input(3, DTS_HD, 192000);
    poll(3, 600, 0);
    decoder_type(3, DTS_HD, 192000);
    poll(3, 150, 0);
    check(earc_held() == 12, "DTS-HD: its word");
    input(3, DTS, 48000);
    check(poll(3, 600, 0) == MODE_PCM && earc_held() == 4, "DTS-HD to DTS: DTS's word");
    input(3, PCM, 48000);
    poll(3, 150, 0);
    check(earc_held() == 3, "DTS-HD, DTS, PCM: LG's word is back");
    input(3, DTS_HD, 192000);
    poll(3, 600, 0);
    decoder_type(3, DTS_HD, 192000);
    poll(3, 150, 0);
    input(3, PCM, 48000);
    poll(3, 150, 0);
    check(earc_held() == 3, "DTS-HD to PCM: LG's word is back");
    input(3, DTS_HD, 192000);
    poll(3, 600, 0);
    decoder_type(3, DTS_HD, 192000);
    poll(3, 150, 0);
    earc_word(2, 6, 0);
    input(3, PCM, 48000);
    poll(3, 150, 0);
    check(earc_held() == 12, "LG wrote the same word itself: it is LG's to change");
    earc_word(2, 1, 1);

    input(3, DTS, 48000);
    poll(3, 600, 0);
    check(earc_held() == 4, "DTS before an app");
    decoder_open_is(1, 0);
    msleep(120);
    connect(1, 0);
    msleep(120);
    check(earc_held() == 4, "HDMI's decoder closed and disconnected: nothing written yet");
    connect(1, 10);
    msleep(120);
    check(earc_held() == 3 && format(0) == 0, "an app in PCM, its word not written by LG: LG's word is back");
    connect(1, 8);
    poll(3, 600, 0);
    check(earc_held() == 4, "DTS again after the app");
    decoder_open_is(1, 0);
    check(earc_word(2, 7, 1) == 15, "an app's own word");
    connect(1, 10);
    msleep(120);
    check(earc_held() == 15, "an app's own word stays");
    earc_word(2, 1, 1);
    connect(1, 8);
    poll(3, 600, 0);
    _gSndOutEarcOnOff = 0;
    input(3, PCM, 48000);
    poll(3, 150, 0);
    check(earc_held() == 4, "eARC off: nothing written");
    _gSndOutEarcOnOff = 1;
    poll(3, 150, 0);
    check(earc_held() == 3, "eARC on again, PCM by now: LG's word is back");
    earc_word(2, 1, 0);
    input(3, NO_AUDIO, 0);
    poll(3, 100, 0);
    input(3, DTS, 48000);
    poll(3, 600, 0);
}

/* The DSP's log of its eARC output, with DTS-HD on the route. */
static void hdmi_stall_tests(void)
{
    u32 commands = param("hdmi_commands");
    inctrl.state = 3;
    dsp_underflow(3);
    poll(3, 300, 0);
    check(param("hdmi_restarts") == 0 && inctrl.state == 3, "one underflow: nothing to restart yet");
    dsp_feed();
    dsp_underflow(3);
    poll(3, 200, 0);
    check(param("hdmi_restarts") == 0, "underflow, feed, underflow: not a stall");
    dsp_underflow(2);
    aud_log_default(3, 1, "mod_arc  0x604c0a10 NOT        _ArcCmd_Set_Outformat. 640:      earc: fs 192000 in_ch 8");
    aud_log_default(3, 1, "earc: ");
    aud_log_default(3, 1, "underflow..");
    aud_log_default(3, 1, "");
    poll(3, 200, 0);
    check(param("hdmi_restarts") == 0 && param("hdmi_commands") == commands, "other lines, and the other DSP's: no command");
    dsp_underflow(3);
    poll(3, 150, 0);
    check(param("hdmi_restarts") == 1 && dsp_runs(), "stall: the DSP's input is started again at the second underflow");
    inctrl.state = 3;
    inctrl.dead = 2;
    dsp_underflow(3);
    dsp_underflow(3);
    poll(3, 150, 0);
    dsp_underflow(3);
    poll(3, 150, 0);
    check(param("hdmi_restarts") == 3 && !dsp_runs(), "a long pause: a start with each line does not take yet");
    commands = param("hdmi_commands");
    poll(3, 400, 0);
    check(param("hdmi_commands") == commands, "no line: no command");
    dsp_underflow(3);
    poll(3, 150, 0);
    check(param("hdmi_restarts") == 4 && dsp_runs(), "pause over: started again");
    dsp_underflow(3);
    msleep(3100);
    dsp_underflow(3);
    poll(3, 150, 0);
    check(param("hdmi_restarts") == 4, "two underflows far apart: not a stall");
    dsp_feed();

    /* A start that does not take, or takes and is not logged, is sent once more. */
    input(3, NO_AUDIO, 0);
    poll(3, 100, 0);
    dsp_stopped();
    inctrl.dead = 1;
    commands = param("hdmi_commands");
    input(3, DTS_HD, 192000);
    poll(3, 700, 0);
    check(dsp_runs() && param("hdmi_commands") - commands == 8, "DTS-HD: a start that did not take is sent again");
    input(3, NO_AUDIO, 0);
    poll(3, 100, 0);
    dsp_stopped();
    dsp_quiet = 1;
    commands = param("hdmi_commands");
    input(3, DTS_HD, 192000);
    poll(3, 900, 0);
    check(dsp_runs() && param("hdmi_commands") - commands == 8, "DTS-HD: started, nothing logged: sent twice, not more");
    dsp_quiet = 0;
    dsp_stopped();
    commands = param("hdmi_commands");
    decoder_type(3, DTS_HD, 192000);
    poll(3, 400, 0);
    check(dsp_runs() && param("hdmi_commands") - commands == 4, "another decoder set up for DTS-HD: started for it");
    check(param("hdmi_restarts") == 4, "none of these counts as a stall");
}

/* The two sites that go on to the hardware return to the harness instead, or are LG's again. */
static void hdmi_sites_return(int on)
{
    static const u32 format_return[2] = {0xa8c27bfd, 0xd65f03c0};  /* ldp x29, x30, [sp], #32; ret */
    static u32 decoder_word, format_words[2];
    u32 back = 0x14000000U | (u32)((((s64)(harness_site_return - (u8 *)(HDMI_DECODER_SITE + 1))) >> 2) & 0x3ffffff);
    if (on) {
        decoder_word = HDMI_DECODER_SITE[1];
        format_words[0] = HDMI_FORMAT_SITE[1];
        format_words[1] = HDMI_FORMAT_SITE[2];
    }
    patch(HDMI_DECODER_SITE + 1, on ? &back : &decoder_word, 1);
    patch(HDMI_FORMAT_SITE + 1, on ? format_return : format_words, 2);
}

static void hdmi_tests(void)
{
    static const u32 nop = 0xd503201f;
    u32 original = *(volatile u32 *)(HDMI_DECODER_SITE + 1), held, commands, overrides;
    long holder;
    decoders[0] = __get_free_pages(0x24000c0, 3);  /* GFP_KERNEL, 8 pages */
    decoders[1] = decoders[0] + 0x4000 / 4;
    memset(decoders[0], 0, 0x8000);

    __logm_fd_alsa_dec = __logm_fd_aud_imc = 0;
    dsp_setup();
    control_setup();
    check(set_param("hdmi", "5") == -22 && set_param("hdmi", "x") == -22 && param("hdmi") == 0, "HDMI: invalid input rejected");
    patch(HDMI_DECODER_SITE + 1, &nop, 1);
    check(set_param("hdmi", "1") == -19 && param("hdmi") == 0 && hdmi_sites_are(0), "HDMI refused on modified LG code");
    patch(HDMI_DECODER_SITE + 1, &original, 1);
    check(set_param("hdmi", "1") == 1 && param("hdmi") == 1 && hdmi_sites_are(1), "HDMI: naming an input arms its hooks");
    hdmi_sites_return(1);

    dsp_stopped();
    _gSndOutEarcOnOff = 1;
    _gMainAudioIndex = 1;
    connect(1, 8);
    input(3, PCM, 48000);
    check(poll(3, 100, 0) == MODE_PCM && earc_word(2, 1, 1) == 3 && format(0) == 0, "HDMI PCM: LG's behaviour");
    input(3, DTS_HD, 192000);
    check(poll(3, 700, &held) == MODE_MAT && held >= 5 && held <= 10, "PCM to DTS-HD: no audio first, then TrueHD's route");
    check(earc_held() == 3, "DTS-HD: LG's service has not written the eARC word");
    check(param("hdmi_route") == 1 && decoder_type(3, DTS_HD, 192000) == RAW_HBR, "DTS-HD: LG's decoder is set up for raw HBR");
    poll(3, 400, 0);
    check(earc_held() == 12, "DTS-HD: the module writes it for the decoder");
    check(dsp_runs() && param("hdmi_commands") == 8, "DTS-HD: the DSP's input is started, for the stream and for its decoder");
    overrides = param("overrides");
    check(earc_word(2, 1, 1) == 12 && earc_word(2, 2, 0) == 12 && earc_word(2, 6, 1) == 12 && param("overrides") - overrides == 3,
          "DTS-HD: the eARC word is TrueHD's passthrough");
    check(earc_word(2, 6, 0) == 12 && earc_word(1, 1, 1) == 3 && earc_word(2, 5, 1) == 11 && format(0) == 0 && format(1) == 1
          && param("overrides") - overrides == 3, "DTS-HD: every other word and the transmitter format are LG's");

    hdmi_stall_tests();

    input(3, NO_AUDIO, 0);
    check(poll(3, 100, 0) == MODE_NONE && param("hdmi_route") == 0 && earc_word(2, 1, 1) == 3, "DTS-HD stopped: the route ends");
    input(3, MAT, 192000);
    commands = param("hdmi_commands");
    check(poll(3, 300, 0) == MODE_MAT && param("hdmi_route") == 0 && decoder_type(3, MAT, 192000) == MAT
          && earc_word(2, 1, 1) == 3 && param("hdmi_commands") == commands, "TrueHD: LG's behaviour");
    msleep(150);
    check(earc_held() == 3, "TrueHD: the eARC word is left to LG");
    input(3, DTS_HD, 192000);
    check(poll(3, 50, &held) == MODE_MAT && !held, "TrueHD to DTS-HD: nothing held back");
    poll(3, 500, 0);
    input(3, AC3, 48000);
    check(poll(3, 50, 0) == MODE_AC3 && param("hdmi_route") == 0 && earc_word(2, 2, 0) == 4, "AC-3: LG's behaviour");

    input(3, PCM, 48000);
    poll(3, 50, 0);
    check(earc_word(2, 1, 0) == 2, "PCM: LG's eARC word");
    commands = param("hdmi_commands");
    input(3, DTS, 48000);
    check(poll(3, 700, &held) == MODE_PCM && held >= 5 && held <= 10 && param("hdmi_route") == 2, "PCM to DTS: no audio first, then PCM");
    check(earc_held() == 4, "DTS: the module writes the eARC word");
    input(3, PCM, 48000);
    poll(3, 100, 0);
    check(earc_word(1, 1, 0) == 2, "PCM again, eARC not in passthrough");
    input(3, DTS, 48000);
    poll(3, 700, 0);
    check(param("hdmi_route") == 2 && earc_held() == 2, "eARC not in passthrough: the word is left to LG");
    check(decoder_type(3, DTS, 48000) == PCM && earc_word(2, 1, 0) == 4 && earc_word(2, 2, 0) == 4 && format(0) == 1,
          "DTS: a PCM decoder, and eARC labelled compressed");
    check(param("hdmi_commands") == commands, "DTS: no DSP command");
    input(3, DTS, 44100);
    check(mode(3) == MODE_DTS && param("hdmi_route") == 0, "DTS at 44.1 kHz: LG's behaviour");

    input(3, DTS, 48000);
    mode(3);
    input(1, DTS_HD, 192000);
    check(mode(1) == MODE_DTS && param("hdmi_route") == 2, "another input's poll changes nothing");
    check(decoder_type(1, PCM, 48000) == PCM && param("hdmi_route") == 0, "another input's decoder ends the route");
    mode(3);
    check(param("hdmi_route") == 2 && format(0) == 1, "DTS again");
    decoder_open_is(1, 0);
    check(earc_word(2, 1, 0) == 2 && format(0) == 0, "HDMI's decoder closed for an app, still connected: LG's eARC word");
    msleep(150);
    check(earc_held() == 2, "decoder closed: the module writes nothing");
    check(mode(3) == MODE_PCM, "decoder closed, DTS still coming in: reported, for LG to open one");
    decoder_open_is(1, 1);
    msleep(150);
    check(earc_held() == 4 && format(0) == 1, "decoder open again: the module writes DTS's eARC word");
    connect(1, 0);
    check(earc_word(2, 1, 0) == 2 && format(0) == 0, "HDMI left: LG's eARC word at once");
    connect(1, 10);
    check(earc_word(2, 1, 0) == 2 && format(0) == 0, "an app's sound: LG's eARC word");
    msleep(150);
    check(param("hdmi_route") == 0 && earc_held() == 2, "HDMI left: the route ends");
    check(poll(3, 100, 0) == MODE_NONE && param("hdmi_route") == 0, "HDMI left, DTS still coming in: no route");
    connect(1, 8);
    check(mode(3) == MODE_PCM && earc_word(2, 1, 0) == 4, "HDMI again: DTS again");
    connect(1, 6);
    input(1, PCM, 48000);
    check(mode(1) == MODE_PCM && earc_word(2, 1, 0) == 2 && format(0) == 0, "another HDMI input: LG's eARC word at once");
    connect(1, 8);
    mode(3);
    _gMainAudioIndex = 0;
    check(earc_word(2, 1, 0) == 2 && format(0) == 0, "main audio on the other decoder: LG's eARC word at once");
    _gMainAudioIndex = 1;

    mode(3);
    check(earc_word(2, 1, 0) == 4, "DTS on eARC");
    _gSndOutEarcOnOff = 0;
    check(earc_word(2, 1, 0) == 2 && format(0) == 0, "DTS, eARC off: LG's eARC word at once");
    check(mode(3) == MODE_NONE && param("hdmi_route") == 0, "DTS, eARC off: no longer read as PCM");
    check(poll(3, 700, &held) == MODE_DTS && held >= 5 && held <= 10, "DTS, eARC off: no audio first, then LG's DTS");
    check(decoder_type(3, DTS, 48000) == DTS && param("hdmi_route") == 0, "DTS, eARC off: LG's decoder is set up for DTS");
    _gSndOutEarcOnOff = 1;
    check(poll(3, 700, &held) == MODE_PCM && held >= 5 && held <= 10 && param("hdmi_route") == 2, "eARC on again: no audio first, then the route");
    dsp_stopped();
    earc_off_at_command = 1;
    commands = param("hdmi_commands");
    input(3, DTS_HD, 192000);
    poll(3, 900, 0);
    check(!_gSndOutEarcOnOff && param("hdmi_commands") - commands == 1 && inctrl.state == 1,
          "eARC goes off during a start: the command under way is the last one");
    _gSndOutEarcOnOff = 1;
    /* Long enough for the whole start, which comes 600 ms after DTS core: none may be under way below. */
    check(poll(3, 900, 0) == MODE_MAT && dsp_runs() && earc_word(2, 1, 1) == 12, "DTS-HD on eARC");
    _gSndOutEarcOnOff = 0;
    commands = param("hdmi_commands");
    dsp_stopped();
    check(earc_word(2, 1, 1) == 3 && poll(3, 700, &held) == MODE_DTS && held >= 5 && held <= 10
          && decoder_type(3, DTS_HD, 192000) == DTS_HD, "DTS-HD, eARC off: no audio first, then LG's DTS");
    check(param("hdmi_route") == 0 && param("hdmi_commands") == commands, "DTS-HD, eARC off: no route and no DSP command");
    input(3, MAT, 192000);
    check(mode(3) == MODE_MAT, "TrueHD, eARC off: LG's behaviour");
    _gSndOutEarcOnOff = 1;
    check(mode(3) == MODE_MAT, "TrueHD, eARC on again: LG's behaviour");
    input(3, NO_AUDIO, 0);
    poll(3, 100, 0);
    input(3, DTS, 48000);
    check(poll(3, 700, 0) == MODE_PCM && format(0) == 1, "DTS again");

    hdmi_word_tests();

    /* Back from another HDMI input, LG plays this one on its other decoder. */
    connect(1, 6);
    connect(0, 8);
    _gMainAudioIndex = 0;
    dsp_stopped();
    input(3, DTS_HD, 192000);
    check(poll(3, 900, 0) == MODE_MAT && param("hdmi_route") == 1 && dsp_runs() && inctrls[1].state == 1 && inctrls[1].mute,
          "DTS-HD on LG's decoder 0: that decoder's DSP input is started");
    inctrl.state = 3;
    dsp_underflow(3);
    dsp_underflow(3);
    poll(3, 150, 0);
    check(dsp_runs() && inctrls[1].state == 1, "DTS-HD on LG's decoder 0, stall: started again");
    decoder_open_is(0, 0);
    dsp_stopped();
    commands = param("hdmi_commands");
    check(earc_word(2, 1, 1) == 3, "DTS-HD's decoder closed for an app: LG's eARC word");
    msleep(300);
    check(param("hdmi_commands") == commands, "DTS-HD's decoder closed: no DSP command");
    decoder_open_is(0, 1);
    input(3, DTS, 48000);
    check(poll(3, 700, 0) == MODE_PCM && earc_word(2, 1, 0) == 4 && format(0) == 1, "DTS on LG's decoder 0");
    holder = sys_open("/dev/earc_route", 2, 0);
    sys_write(holder, "1", 1);
    check(earc_word(2, 1, 1) == 2 && format(0) == 0, "an app's lease has eARC");
    decoder_type(3, DTS_HD, 192000);
    msleep(150);
    check(earc_held() == 2, "an app's lease: the module writes nothing");
    mode(3);
    sys_close(holder);
    flush_delayed_fput();
    check(format(0) == 1, "lease gone: DTS from HDMI again");

    check(set_param("enabled", "0") == 1 && mode(3) == MODE_DTS && format(0) == 0, "enabled=0 is LG's behaviour");
    msleep(100);
    check(param("hdmi_route") == 0 && set_param("enabled", "1") == 1 && mode(3) == MODE_PCM, "enabled=1: DTS again");

    dsp_stopped();
    input(3, DTS_HD, 192000);
    input(1, DTS_HD, 192000);
    check(set_param("hdmi", "3") == 1 && mode(3) == MODE_DTS, "HDMI 3 named instead: HDMI 1 is LG's");
    connect(0, 6);
    check(poll(1, 1000, 0) == MODE_MAT && dsp_runs(), "HDMI 3: DTS-HD is started");
    check(!dsp_errors, "no unexpected DSP command");
    check(!status_reads, "no status file of the DSP was ever read");

    check(set_param("hdmi", "0") == 1 && hdmi_sites_are(0) && param("hdmi_route") == 0, "HDMI off removes the hooks");
    commands = param("hdmi_commands");
    dsp_underflow(3);
    dsp_underflow(3);
    msleep(500);
    check(param("hdmi_commands") == commands, "HDMI off: no DSP command");
    hdmi_stock_tests();
    hdmi_sites_return(0);
    hdmi_stress_test();
}
