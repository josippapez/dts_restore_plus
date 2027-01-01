/* harness.c's tests of target/legacy-audio/optical.h: LG's own connect of its outputs, its list of
 * connected outputs and its handler of the optical output type, with a fake receiver and ES renderer. */
extern int sndout_open(void *, void *), sndout_connect(void *, void *), sndout_disconnect(void *, void *);
extern int sndout_spdif_output_type(void *, void *);
extern void _spdif_connect_output(u32);
extern volatile u32 __logm_fd_aud_hal, __logm_fd_aud_render, __logm_fd_aud_rm, __logm_fd_aud_cm;

#define OPTICAL_CONNECT_SITE ((u32 *)_spdif_connect_output + 0x88 / 4)
#define OPTICAL_TYPE_SITE ((u32 *)sndout_spdif_output_type + 0x34 / 4)
#define OPTICAL_TYPES ((volatile u32 *)(gAlsaSndoutOutputInfo + 0x268))  /* held: optical, ARC */
#define OPENED (*(volatile u32 *)(gAlsaSndoutOutputInfo + 0x294))
#define OPTICAL_ENCODED (*(volatile u32 *)g_AudSpdifIecOutEncodedType)
enum { SPEAKERS = 1, OPTICAL = 2 };
/* LG's decoder state: its input (8: HDMI 1) at +0x18 and codec at +0x20. */
#define CODEC optical_decoder[0x20 / 4]
enum { CODEC_PCM = 1, CODEC_AC3 = 2 };
static u32 optical_decoder[0x40] = {[0x18 / 4] = 8, [0x20 / 4] = CODEC_PCM};

static int optical_sites_are(int brk)
{
    return *(volatile u32 *)OPTICAL_CONNECT_SITE == (brk ? 0xd4298620 : 0x2a0003f8)
        && *(volatile u32 *)OPTICAL_TYPE_SITE == (brk ? 0xd4298620 : 0xb9026813);
}

/* LG's service connects or disconnects an output for its decoders (input 1). */
static void output(u32 which, int on)
{
    u64 value[24] = {0};
    value[9] = which;
    value[10] = 1;
    check((on ? sndout_connect : sndout_disconnect)((void *)0, value) == 0, "LG's output connect or disconnect");
}

static void types(u64 optic, u64 arc)
{
    u64 value[24] = {0};
    value[9] = optic;
    value[10] = arc;
    sndout_spdif_output_type((void *)0, value);
}

static int plays_raw(void)
{
    return OPTICAL_PORT == device && OPTICAL_ENCODED == 5 && param("hdmi_optical_to") == 2;
}

static int plays_mixer(void)
{
    return OPTICAL_PORT == MIXER_DEVICE && OPTICAL_ENCODED == 0 && param("hdmi_optical_to") == 1;
}

/* LG's decoder_start connects the outputs. */
static void start(void)
{
    sndout_connect_output(_gMainAudioIndex);
}

static void dts_plays(void)
{
    input(3, DTS, 48000);
    check(poll(3, 700, 0) == MODE_PCM && param("hdmi_route") == 2, "optical: DTS routed");
    start();
    poll(3, 400, 0);
    check(plays_raw() && param("hdmi_optical_out") == 75, "optical: LG's connect gets the input's raw data");
}

static int optical_stress_worker(void *argument)
{
    while (!kthread_should_stop()) {
        for (u32 index = 0; index < 64; index++) {
            if (argument)
                _spdif_connect_output(7);
            else
                mode(3);
            stress_expect(OPTICAL_PORT == device || OPTICAL_PORT == MIXER_DEVICE);
            __atomic_add_fetch(&stress_calls, 1, __ATOMIC_RELAXED);
        }
        msleep(1);
    }
    return 0;
}

static void optical_stress_test(void)
{
    void *workers[3];
    u32 index;
    stress_calls = stress_errors = 0;
    input(3, DTS, 48000);
    for (index = 0; index < 3; index++) {
        workers[index] = kthread_create_on_node(optical_stress_worker, (void *)(u64)(index == 2), -1, "optical-stress");
        wake_up_process(workers[index]);
    }
    for (index = 0; index < 20; index++) {
        check(set_param("hdmi_optical", index & 1 ? "0" : "1") == 1, "optical toggled");
        msleep(20);
    }
    for (index = 0; index < 3; index++)
        kthread_stop(workers[index]);
    printk("\0016LEGACY_AUDIO: optical stress calls=%u errors=%u\n", stress_calls, stress_errors);
    check(stress_calls > 1000 && !stress_errors && optical_sites_are(0), "concurrent connects across arming and removal");
}

static void optical_tests(void)
{
    static const u32 nop = 0xd503201f;
    u32 original = *(volatile u32 *)(OPTICAL_CONNECT_SITE + 3), again, calls, held, word;
    u64 opened[24] = {0};

    __logm_fd_aud_hal = __logm_fd_aud_render = __logm_fd_aud_rm = __logm_fd_aud_cm = 0;
    es_device = device;
    main_decoder = optical_decoder;
    MIXER_DEVICE = output_table;
    OPENED = 0;
    gAlsaSndoutOutputInfo[0x2f8] = 1;  /* the first connect's default settings are done: they go to the hardware */
    opened[9] = SPEAKERS;
    check(sndout_open((void *)0, opened) == 0, "LG opens the speakers");
    opened[9] = OPTICAL;
    check(sndout_open((void *)0, opened) == 0 && OPENED == 3, "LG opens optical");
    _gSndOutEarcOnOff = 0;
    _gMainAudioIndex = 1;
    connect(0, 0);
    connect(1, 8);
    decoder_open_is(1, 1);
    input(3, NO_AUDIO, 0);
    output(OPTICAL, 1);
    types(7, 10);
    check(set_param("hdmi", "1") == 1 && optical_sites_are(0), "optical off: LG's code at its sites");
    hdmi_sites_return(1);
    input(3, DTS, 48000);
    check(poll(3, 700, 0) == MODE_DTS && param("hdmi_route") == 0, "optical off: DTS is LG's DTS");
    start();
    check(OPTICAL_PORT == MIXER_DEVICE && OPTICAL_ENCODED == 0, "optical off: LG's own connect");

    check(set_param("hdmi_optical", "2") == -22 && set_param("hdmi_optical", "x") == -22, "optical: invalid input rejected");
    patch(OPTICAL_CONNECT_SITE + 3, &nop, 1);
    check(set_param("hdmi_optical", "1") == -19 && param("hdmi_optical") == 0 && optical_sites_are(0) && hdmi_sites_are(1),
          "optical refused on modified LG code, HDMI to eARC stays");
    patch(OPTICAL_CONNECT_SITE + 3, &original, 1);
    check(set_param("hdmi_optical", "1") == 1 && optical_sites_are(1), "optical: its two hooks are armed");

    input(3, PCM, 48000);
    poll(3, 200, 0);
    start();
    poll(3, 300, 0);
    check(plays_mixer() && param("hdmi_optical_out") == 70 && param("hdmi_optical_again") == 0, "optical, PCM: LG's own connect");
    word = earc_held();
    input(3, DTS, 48000);
    check(poll(3, 700, &held) == MODE_PCM && held >= 5 && held <= 10 && param("hdmi_route") == 2,
          "optical, PCM to DTS: no audio first, then PCM");
    start();
    check(*(volatile u8 *)(gAlsaSndoutOutputInfo + 0x2f9) == 1 && decoder.mode == 0 && decoder.index == 1
          && connected.index == 1 && connected.output == 2, "optical, DTS: LG's own bypass");
    poll(3, 600, 0);
    again = param("hdmi_optical_again");
    check(plays_raw() && param("hdmi_optical_out") == 75, "optical, DTS: the input's raw data");
    check(earc_held() == word && format(0) == 0, "optical, DTS: eARC's word and format are LG's");
    input(3, NO_AUDIO, 0);
    poll(3, 400, 0);
    check(plays_raw() && param("hdmi_optical_again") == again, "optical, DTS paused: nothing connected");
    input(3, DTS, 48000);
    check(poll(3, 300, &held) == MODE_PCM && !held && param("hdmi_optical_again") == again, "optical, DTS goes on");
    input(3, PCM, 48000);
    poll(3, 400, 0);
    check(plays_mixer() && param("hdmi_optical_out") == 70 && param("hdmi_optical_again") == again + 1,
          "optical, DTS to PCM with no connect from LG: one is asked for");
    check(OPTICAL_TYPES[0] == 7 && OPTICAL_TYPES[1] == 10, "optical: LG's output types stay");

    /* LG closes its decoder on "no audio" and starts one for what comes next. */
    again = param("hdmi_optical_again");
    decoder_open_is(1, 0);
    input(3, DTS, 48000);
    check(poll(3, 700, 0) == MODE_PCM, "optical, DTS with LG's decoder closed");
    decoder_open_is(1, 1);
    start();
    poll(3, 400, 0);
    check(plays_raw() && param("hdmi_optical_again") == again, "optical, LG starts its decoder: no connect of ours");
    input(3, PCM, 48000);
    poll(3, 400, 0);
    check(plays_mixer() && param("hdmi_optical_again") == again + 1, "optical, PCM again");

    /* LG connected before the route was live: nothing of its own follows. */
    input(3, DTS, 48000);
    poll(3, 1000, 0);
    check(plays_raw() && param("hdmi_optical_again") == again + 2, "optical, LG connected too early: one is asked for");

    _spdif_connect_output(1);
    check(OPTICAL_PORT == MIXER_DEVICE && OPTICAL_ENCODED == 0 && param("hdmi_optical_out") == 10, "a sound bar's optical: LG's PCM");
    start();
    poll(3, 100, 0);

    /* An app plays on LG's decoder, then HDMI again. */
    decoder_open_is(1, 0);
    connect(1, 0);
    connect(1, 10);
    decoder_open_is(1, 1);
    start();
    check(OPTICAL_PORT == MIXER_DEVICE && OPTICAL_ENCODED == 0, "optical, an app's sound: LG's own connect");
    connect(1, 8);
    dts_plays();

    /* The speakers beside optical, as LG's "TV speaker + Optical" has it. */
    output(SPEAKERS, 1);
    check(mode(3) == MODE_NONE && param("hdmi_route") == 0, "speakers on too: DTS no longer read as PCM");
    check(poll(3, 700, &held) == MODE_DTS && held >= 5 && held <= 10, "speakers on too: no audio first, then LG's DTS");
    start();
    check(OPTICAL_PORT == MIXER_DEVICE && OPTICAL_ENCODED == 0, "speakers on too: LG's own connect");
    output(SPEAKERS, 0);
    dts_plays();
    output(OPTICAL, 0);
    check(mode(3) == MODE_NONE && param("hdmi_route") == 0 && poll(3, 700, 0) == MODE_DTS, "optical disconnected: LG's DTS");
    output(OPTICAL, 1);
    dts_plays();

    types(1, 10);
    check(OPTICAL_TYPES[0] == 1 && OPTICAL_PORT == MIXER_DEVICE && OPTICAL_ENCODED == 0 && param("hdmi_optical_out") == 10,
          "the user picks PCM: LG's own connect at once");
    check(mode(3) == MODE_NONE && poll(3, 700, 0) == MODE_DTS, "the user picks PCM: LG's DTS");
    types(7, 10);
    dts_plays();
    types(0x4454534300000003, 11);
    check(OPTICAL_TYPES[0] == 7 && OPTICAL_TYPES[1] == 10 && OPTICAL_PORT == device, "the thread's write changes no type");

    input(3, NO_AUDIO, 0);
    poll(3, 100, 0);
    input(3, DTS_HD, 192000);
    check(poll(3, 700, 0) == MODE_DTS && param("hdmi_route") == 0 && decoder_type(3, DTS_HD, 192000) == DTS_HD, "optical: DTS-HD is LG's");
    input(3, AC3, 48000);
    check(poll(3, 100, 0) == MODE_AC3, "optical: AC-3 is LG's");
    CODEC = CODEC_AC3;
    again = param("hdmi_optical_again");
    start();
    poll(3, 400, 0);
    check(plays_raw(), "optical, AC-3: LG's own bypass");
    CODEC = CODEC_PCM;
    input(3, PCM, 48000);
    poll(3, 400, 0);
    check(param("hdmi_optical_again") == again, "optical, AC-3 to PCM: left to LG");

    /* No ES renderer: LG's bypass plays its mixer. */
    es_device = 0;
    input(3, NO_AUDIO, 0);
    poll(3, 100, 0);
    again = param("hdmi_optical_again");
    input(3, DTS, 48000);
    poll(3, 600, 0);
    start();
    poll(3, 1500, 0);
    check(param("hdmi_optical_again") == again + 3 && param("hdmi_route") == 0 && mode(3) == MODE_DTS, "no raw data: three tries, then LG's DTS");
    calls = connected.calls;
    poll(3, 1000, 0);
    check(connected.calls == calls && mode(3) == MODE_DTS, "no raw data: nothing more is connected");
    es_device = device;
    connect(1, 0);
    msleep(100);
    connect(1, 8);
    dts_plays();

    /* Optical closed, still in LG's list: its handler connects nothing. */
    OPENED = 1;
    OPTICAL_PORT = 0;
    again = param("hdmi_optical_again");
    calls = connected.calls;
    poll(3, 2000, 0);
    check(param("hdmi_optical_again") == again + 3 && connected.calls == calls && mode(3) == MODE_DTS, "optical closed: three tries, no more");
    OPENED = 3;
    connect(1, 0);
    msleep(100);
    connect(1, 8);
    dts_plays();

    _gSndOutEarcOnOff = 1;
    earc_word(2, 1, 0);
    poll(3, 1200, 0);
    check(param("hdmi_route") == 2 && earc_held() == 4 && format(0) == 1, "eARC on: DTS goes there, as without optical");
    _gSndOutEarcOnOff = 0;
    poll(3, 1200, 0);
    dts_plays();

    check(set_param("enabled", "0") == 1 && mode(3) == MODE_DTS, "optical, enabled=0: LG's DTS");
    start();
    check(OPTICAL_PORT == MIXER_DEVICE && OPTICAL_ENCODED == 0 && set_param("enabled", "1") == 1, "optical, enabled=0: LG's own connect");
    input(3, NO_AUDIO, 0);
    poll(3, 200, 0);
    dts_plays();
    check(set_param("hdmi_optical", "0") == 1 && optical_sites_are(0) && hdmi_sites_are(1), "optical off again: its hooks are gone");
    check(mode(3) == MODE_NONE && poll(3, 700, 0) == MODE_DTS, "optical off again: no audio first, then LG's DTS");
    start();
    check(OPTICAL_PORT == MIXER_DEVICE && OPTICAL_ENCODED == 0, "optical off again: LG's own connect");
    optical_stress_test();
    check(set_param("hdmi", "0") == 1 && hdmi_sites_are(0), "HDMI off");
    hdmi_sites_return(0);
    output(OPTICAL, 0);
    MIXER_DEVICE = OPTICAL_PORT = 0;
    main_decoder = 0;
    _gSndOutEarcOnOff = 1;
}
