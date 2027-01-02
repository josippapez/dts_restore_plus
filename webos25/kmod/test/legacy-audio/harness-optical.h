/* harness.c's tests of target/legacy-audio/optical.h: LG's own connect of its outputs, its list of
 * connected outputs, its handler of the optical output type and its setup of an HDMI input, with a fake
 * receiver, ES renderer and audio service, and what LG's DSP makes of the input's data. */
extern int sndout_open(void *, void *), sndout_connect(void *, void *), sndout_disconnect(void *, void *);
extern int sndout_spdif_output_type(void *, void *);
extern void _spdif_connect_output(u32);
extern int _AUDIO_SetDecoderParam_Input(void *);
extern volatile u32 __logm_fd_aud_hal, __logm_fd_aud_render, __logm_fd_aud_rm, __logm_fd_aud_cm;

#define OPTICAL_CONNECT_SITE ((u32 *)_spdif_connect_output + 0x88 / 4)
#define OPTICAL_TYPE_SITE ((u32 *)sndout_spdif_output_type + 0x34 / 4)
#define OPTICAL_TYPES ((volatile u32 *)(gAlsaSndoutOutputInfo + 0x268))  /* held: optical, ARC */
#define OPENED (*(volatile u32 *)(gAlsaSndoutOutputInfo + 0x294))
#define OPTICAL_ENCODED (*(volatile u32 *)g_AudSpdifIecOutEncodedType)
enum { SPEAKERS = 1, OPTICAL = 2 };
/* LG's decoder: its input (8: HDMI 1) at +0x18, codec at +0x20, the input's channels at +0x68, the branch of the
 * HDMI input it drops at +0x21dc (0x100 the decoder's, 0x108 the output's) and its modules at +0x21f8. */
#define DECODER decoders[1]
#define CODEC DECODER[0x20 / 4]
#define CHANNELS DECODER[0x68 / 4]
#define DROPPED DECODER[0x21dc / 4]
enum { CODEC_PCM = 1, CODEC_AC3 = 2 };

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

/* What the receiver makes of optical. LG's DSP (03.53.45) hands the HDMI input on as 32-bit samples in mode 0
 * and packs their upper halves, high byte first, in mode 1, whatever they hold (_Hdmi_WritePcmData and
 * _Hdmi_FeedData). Its optical output sends an ES renderer's data as 16-bit words marked as compressed
 * (irqout_fill_es), and anything else as 32-bit samples marked as PCM (irqout_fill_pcm2). */
enum { HEARS_NOTHING, HEARS_PCM, HEARS_BITSTREAM, HEARS_NOISE };

static u32 hears(void)
{
    static const u32 burst[2] = {0xf872, 0x4e1f};
    u32 type = hdmi_in[3].type, packed = hdmi_setup.mode == 1, index;
    u8 bytes[8];
    if (type == NO_AUDIO)
        return HEARS_NOTHING;
    if (OPTICAL_PORT == MIXER_DEVICE)
        return type == PCM && !packed ? HEARS_PCM : HEARS_NOISE;
    for (index = 0; index < 2; index++) {
        u32 sample = (type == PCM ? 0x0102 : burst[index]) << 16;
        if (packed) {
            bytes[index * 2] = (u8)(sample >> 24);
            bytes[index * 2 + 1] = (u8)(sample >> 16);
        } else {
            bytes[index * 4] = (u8)sample;
            bytes[index * 4 + 1] = (u8)(sample >> 8);
            bytes[index * 4 + 2] = (u8)(sample >> 16);
            bytes[index * 4 + 3] = (u8)(sample >> 24);
        }
    }
    return (u32)(bytes[0] << 8 | bytes[1]) == burst[0] && (u32)(bytes[2] << 8 | bytes[3]) == burst[1]
        ? HEARS_BITSTREAM : HEARS_NOTHING;
}

/* LG's decoder_start: it opens the decoder, sets it up, connects the outputs and starts the renderers. */
static void start(void)
{
    decoder_open_is(1, 1);
    DROPPED = 0x108;
    DECODER[0x21e0 / 4] = 1;
    check(_AUDIO_SetDecoderParam_Input(DECODER) == 0x10, "LG's input setup");
    sndout_connect_output(_gMainAudioIndex);
    DROPPED = 0x100;
}

/* LG's service: closes the decoder once it has seen no audio for a while, and starts one for a new format, unless
 * it has no route for it. */
static struct { u32 closes_after, none, format, noise; } service = {.closes_after = 200};

static u32 serve(u32 ms, u32 *held)
{
    u32 answer = 0, count = 0;
    for (; ms; ms -= 50) {
        answer = mode(3);
        if (answer == MODE_NONE) {
            count++;
            service.none += 50;
            if (service.none >= service.closes_after) {
                decoder_open_is(1, 0);
                service.format = 0;
            }
        } else {
            service.none = 0;
            if (answer != service.format && answer != MODE_DTS) {
                CODEC = answer == MODE_PCM ? CODEC_PCM : CODEC_AC3;
                start();
            }
            service.format = answer;
        }
        msleep(50);
        service.noise += *(volatile u64 *)(decoder_info + 0x68) && hears() == HEARS_NOISE;
    }
    if (held)
        *held = count;
    return answer;
}

static void dts_plays(void)
{
    input(3, DTS, 48000);
    check(serve(1200, 0) == MODE_PCM && param("hdmi_route") == 2, "optical: DTS routed");
    check(plays_raw() && param("hdmi_optical_out") == 75, "optical: LG's connect gets the input's raw data");
    check(hears() == HEARS_BITSTREAM, "optical: the receiver hears DTS");
}

static void dsp_spdif_underflow(void)
{
    aud_log_default(3, 1, "irq_out  0x604b4978 NOT                 do_underflow. 377: (ignored:2988)      spdif: underflow..");
}

static int optical_stress_worker(void *argument)
{
    while (!kthread_should_stop()) {
        for (u32 index = 0; index < 64; index++) {
            if (argument) {
                _AUDIO_SetDecoderParam_Input(DECODER);
                _spdif_connect_output(7);
            } else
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

/* DTS and PCM follow each other, as the service above and a slower or a stuck one take it. */
static void optical_format_tests(void)
{
    u32 again, packs, held, blocked, fed, ms, empty;
    /* DTS stops for a moment, and for long enough that LG closes its decoder. */
    again = param("hdmi_optical_again");
    input(3, NO_AUDIO, 0);
    serve(150, 0);
    check(plays_raw(), "optical, DTS paused: nothing connected");
    input(3, DTS, 48000);
    check(serve(300, &held) == MODE_PCM && !held && hears() == HEARS_BITSTREAM, "optical, DTS goes on");
    input(3, NO_AUDIO, 0);
    serve(1000, 0);
    packs = param("hdmi_optical_packs");
    dts_plays();
    check(param("hdmi_optical_packs") == packs + 1, "optical, DTS after a long pause: LG's new decoder is set up for it");

    /* PCM with LG's decoder still set up for DTS would be noise in its mixer. */
    service.noise = 0;
    input(3, PCM, 48000);
    check(serve(1000, &held) == MODE_PCM && held >= 5 && held <= 10, "optical, DTS to PCM: no audio first");
    check(hdmi_setup.mode == 0 && plays_mixer() && param("hdmi_optical_out") == 70 && hears() == HEARS_PCM, "optical, DTS to PCM: LG's own PCM");
    check(!service.noise && param("hdmi_optical_again") == again, "optical, DTS to PCM: no noise, no connect of ours");
    dts_plays();
    service.closes_after = 1500;
    service.noise = 0;
    input(3, PCM, 48000);
    check(serve(1000, 0) == MODE_NONE, "optical, DTS to PCM, LG slow to close: still no audio");
    sndout_connect_output(1);
    check(OPTICAL_PORT == device && hears() == HEARS_NOTHING, "optical, LG connects meanwhile: not its mixer");
    check(serve(1500, 0) == MODE_PCM && hears() == HEARS_PCM && !service.noise, "optical, LG closed it at last: PCM");
    service.closes_after = 200;

    /* LG keeps its PCM decoder for DTS: the raw data would be 32-bit samples, which no receiver knows. */
    service.closes_after = ~0U;
    input(3, DTS, 48000);
    serve(900, 0);
    check(OPTICAL_PORT == device && hdmi_setup.mode == 0 && hears() == HEARS_NOTHING, "optical, LG kept its PCM decoder: silence, not noise");
    check(serve(700, 0) == MODE_NONE || mode(3) == MODE_DTS, "optical, LG kept its PCM decoder: DTS is left to LG");
    service.closes_after = 200;
    serve(1000, 0);
    connect(1, 0);
    msleep(100);
    connect(1, 8);
    decoder_open_is(1, 0);
    dts_plays();

    /* eARC takes the input's 32-bit samples. */
    _gSndOutEarcOnOff = 1;
    earc_word(2, 1, 0);
    check(serve(1200, 0) == MODE_PCM && param("hdmi_route") == 2 && hdmi_setup.mode == 0, "eARC on: LG's decoder is set up as LG does");
    check(earc_held() == 4 && format(0) == 1, "eARC on: DTS goes there, as without optical");
    _gSndOutEarcOnOff = 0;
    check(serve(1200, 0) == MODE_PCM && hears() == HEARS_BITSTREAM, "eARC off: DTS on optical again");

    /* The values kept for the report. */
    fed = param("hdmi_optical_fed"); blocked = param("hdmi_optical_blocked");
    ms = param("hdmi_optical_ms"); empty = param("hdmi_optical_empty");
    serve(1000, 0);
    check(param("hdmi_optical_fed") == fed + 20 && param("hdmi_optical_blocked") == blocked, "report: LG lets the data through");
    check(param("hdmi_optical_ms") - ms >= 800 && param("hdmi_optical_ms") - ms <= 3000, "report: how long DTS played");
    DROPPED = 0x108;
    serve(200, 0);
    DROPPED = 0x100;
    dsp_spdif_underflow();
    dsp_underflow(3);
    check(param("hdmi_optical_blocked") == blocked + 4 && param("hdmi_optical_empty") == empty + 1, "report: LG blocks the data, the output runs empty");
    input(3, PCM, 48000);
    serve(1000, 0);
    fed = param("hdmi_optical_fed"); ms = param("hdmi_optical_ms");
    dsp_spdif_underflow();
    serve(500, 0);
    check(param("hdmi_optical_fed") == fed && param("hdmi_optical_ms") == ms && param("hdmi_optical_empty") == empty + 1,
          "report: nothing counted in PCM");
    dts_plays();

    /* LG sets up its other decoder, from another input. */
    packs = param("hdmi_optical_packs");
    decoders[0][0x18 / 4] = 5;
    decoders[0][0x20 / 4] = CODEC_PCM;
    decoders[0][0x68 / 4] = 2;
    _AUDIO_SetDecoderParam_Input(decoders[0]);
    check(hdmi_setup.mode == 0 && hdmi_setup.port == 0 && param("hdmi_optical_packs") == packs, "another decoder: LG's own setup");
    hdmi_setup.mode = 1;
}

static void optical_tests(void)
{
    static u32 input_module[0x40 / 4] = {[0x34 / 4] = 0x10, [0x38 / 4] = 1}, decoder_device[0x100 / 4] __attribute__((aligned(8)));
    static const u32 nop = 0xd503201f;
    u32 original = *(volatile u32 *)(OPTICAL_CONNECT_SITE + 3), again, packs, calls, held, word;
    u64 opened[24] = {0};

    __logm_fd_aud_hal = __logm_fd_aud_render = __logm_fd_aud_rm = __logm_fd_aud_cm = 0;
    es_device = device;
    *(void *volatile *)(decoder_device + 0xb0 / 4) = input_module;
    decoder_device[0xa8 / 4] = 1;  /* modules */
    *(void *volatile *)(decoders[0] + 0x21f8 / 4) = *(void *volatile *)(DECODER + 0x21f8 / 4) = decoder_device;
    DECODER[0x18 / 4] = 8;
    CODEC = CODEC_PCM;
    CHANNELS = 2;
    main_decoder = DECODER;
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
    check(serve(700, 0) == MODE_DTS && param("hdmi_route") == 0, "optical off: DTS is LG's DTS");
    start();
    check(OPTICAL_PORT == MIXER_DEVICE && OPTICAL_ENCODED == 0, "optical off: LG's own connect");

    check(set_param("hdmi_optical", "2") == -22 && set_param("hdmi_optical", "x") == -22, "optical: invalid input rejected");
    patch(OPTICAL_CONNECT_SITE + 3, &nop, 1);
    check(set_param("hdmi_optical", "1") == -19 && param("hdmi_optical") == 0 && optical_sites_are(0) && hdmi_sites_are(1),
          "optical refused on modified LG code, HDMI to eARC stays");
    patch(OPTICAL_CONNECT_SITE + 3, &original, 1);
    check(set_param("hdmi_optical", "1") == 1 && optical_sites_are(1), "optical: its two hooks are armed");

    input(3, PCM, 48000);
    serve(500, 0);
    check(plays_mixer() && param("hdmi_optical_out") == 70 && param("hdmi_optical_again") == 0, "optical, PCM: LG's own connect");
    check(hdmi_setup.mode == 0 && hdmi_setup.port == 3 && hears() == HEARS_PCM, "optical, PCM: LG's own input setup");
    word = earc_held();
    CHANNELS = 6;  /* as the source had it before */
    hdmi_setup.channels = DECODER[0x2134 / 4] = 0;
    input(3, DTS, 48000);
    check(serve(700, &held) == MODE_PCM && held >= 5 && held <= 10 && param("hdmi_route") == 2,
          "optical, PCM to DTS: no audio first, then PCM");
    check(*(volatile u8 *)(gAlsaSndoutOutputInfo + 0x2f9) == 1 && decoder.mode == 0 && decoder.index == 1
          && connected.index == 1 && connected.output == 2, "optical, DTS: LG's own bypass");
    check(hdmi_setup.mode == 1 && hdmi_setup.port == 3 && !hdmi_setup.channels && param("hdmi_optical_packs") == 1,
          "optical, DTS: LG sets up the input as AC-3's");
    check(CODEC == CODEC_PCM && DECODER[0x2134 / 4] == 10, "optical, DTS: LG's decoder is still its PCM decoder");
    CHANNELS = 2;
    serve(600, 0);
    again = param("hdmi_optical_again");
    check(plays_raw() && param("hdmi_optical_out") == 75 && hears() == HEARS_BITSTREAM, "optical, DTS: the receiver hears DTS");
    check(earc_held() == word && format(0) == 0, "optical, DTS: eARC's word and format are LG's");
    check(OPTICAL_TYPES[0] == 7 && OPTICAL_TYPES[1] == 10, "optical: LG's output types stay");
    optical_format_tests();

    /* Something connected LG's mixer after its decoder: one more connect is asked for. */
    again = param("hdmi_optical_again");
    _spdif_connect_output(1);
    serve(600, 0);
    check(plays_raw() && param("hdmi_optical_again") == again + 1, "optical, DTS with LG's mixer connected: one is asked for");

    _spdif_connect_output(1);
    check(OPTICAL_PORT == MIXER_DEVICE && OPTICAL_ENCODED == 0 && param("hdmi_optical_out") == 10, "a sound bar's optical: LG's PCM");
    start();
    serve(100, 0);

    /* An app plays on LG's decoder, then HDMI again. */
    decoder_open_is(1, 0);
    connect(1, 0);
    connect(1, 10);
    start();
    check(OPTICAL_PORT == MIXER_DEVICE && OPTICAL_ENCODED == 0, "optical, an app's sound: LG's own connect");
    connect(1, 8);
    start();
    dts_plays();

    /* The speakers beside optical, as LG's "TV speaker + Optical" has it. */
    output(SPEAKERS, 1);
    check(mode(3) == MODE_NONE && param("hdmi_route") == 0, "speakers on too: DTS no longer read as PCM");
    check(serve(700, &held) == MODE_DTS && held >= 5 && held <= 10, "speakers on too: no audio first, then LG's DTS");
    start();
    check(OPTICAL_PORT == MIXER_DEVICE && OPTICAL_ENCODED == 0, "speakers on too: LG's own connect");
    output(SPEAKERS, 0);
    dts_plays();
    output(OPTICAL, 0);
    check(mode(3) == MODE_NONE && param("hdmi_route") == 0 && serve(700, 0) == MODE_DTS, "optical disconnected: LG's DTS");
    output(OPTICAL, 1);
    dts_plays();

    types(1, 10);
    check(OPTICAL_TYPES[0] == 1 && OPTICAL_PORT == MIXER_DEVICE && OPTICAL_ENCODED == 0 && param("hdmi_optical_out") == 10,
          "the user picks PCM: LG's own connect at once");
    check(mode(3) == MODE_NONE && serve(700, 0) == MODE_DTS, "the user picks PCM: LG's DTS");
    types(7, 10);
    dts_plays();
    types(0x4454534300000003, 11);
    check(OPTICAL_TYPES[0] == 7 && OPTICAL_TYPES[1] == 10 && OPTICAL_PORT == device, "the thread's write changes no type");

    input(3, NO_AUDIO, 0);
    serve(100, 0);
    input(3, DTS_HD, 192000);
    check(serve(700, 0) == MODE_DTS && param("hdmi_route") == 0 && decoder_type(3, DTS_HD, 192000) == DTS_HD, "optical: DTS-HD is LG's");
    input(3, AC3, 48000);
    check(serve(100, 0) == MODE_AC3, "optical: AC-3 is LG's");
    again = param("hdmi_optical_again");
    packs = param("hdmi_optical_packs");
    serve(400, 0);
    check(plays_raw() && hdmi_setup.mode == 1 && hears() == HEARS_BITSTREAM, "optical, AC-3: LG's own bypass and input setup");
    input(3, PCM, 48000);
    check(serve(400, &held) == MODE_PCM && !held && hears() == HEARS_PCM, "optical, AC-3 to PCM: at once");
    check(param("hdmi_optical_again") == again && param("hdmi_optical_packs") == packs, "optical, AC-3 and PCM: left to LG");

    /* No ES renderer: LG's bypass plays its mixer. */
    es_device = 0;
    input(3, NO_AUDIO, 0);
    serve(100, 0);
    again = param("hdmi_optical_again");
    input(3, DTS, 48000);
    serve(2100, 0);
    check(param("hdmi_optical_again") == again + 3 && param("hdmi_route") == 0 && mode(3) == MODE_DTS, "no raw data: three tries, then LG's DTS");
    calls = connected.calls;
    serve(1000, 0);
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
    serve(2000, 0);
    check(param("hdmi_optical_again") == again + 3 && connected.calls == calls && mode(3) == MODE_DTS, "optical closed: three tries, no more");
    OPENED = 3;
    connect(1, 0);
    msleep(100);
    connect(1, 8);
    dts_plays();

    check(set_param("enabled", "0") == 1 && mode(3) == MODE_DTS, "optical, enabled=0: LG's DTS");
    start();
    check(OPTICAL_PORT == MIXER_DEVICE && OPTICAL_ENCODED == 0 && set_param("enabled", "1") == 1, "optical, enabled=0: LG's own connect");
    input(3, NO_AUDIO, 0);
    serve(200, 0);
    dts_plays();
    check(set_param("hdmi_optical", "0") == 1 && optical_sites_are(0) && hdmi_sites_are(1), "optical off again: its hooks are gone");
    check(mode(3) == MODE_NONE && serve(700, 0) == MODE_DTS, "optical off again: no audio first, then LG's DTS");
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
