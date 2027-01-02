typedef unsigned long u64;
typedef long s64;
typedef unsigned int u32;
typedef unsigned char u8;

extern const u8 real_module[], real_module_end[];
extern u8 harness_bss_start[], harness_bss_end[];

/* Kernel symbols: run.sh defines each from the capture's kallsyms at link time. */
extern int printk(const char *, ...);
extern long sys_init_module(const void *, u64, const char *);
extern long sys_delete_module(const char *, unsigned int);
extern long sys_open(const char *, int, int);
extern long sys_read(unsigned int, char *, u64);
extern long sys_write(unsigned int, const char *, u64);
extern long sys_close(unsigned int);
extern long sys_mkdir(const char *, int);
extern long sys_mount(const char *, const char *, const char *, u64, const void *);
extern void flush_delayed_fput(void);
extern int aarch64_insn_patch_text(void **, u32 *, int);
extern void get_online_cpus(void), put_online_cpus(void);
extern void *kthread_create_on_node(int (*)(void *), void *, int, const char *, ...);
extern int wake_up_process(void *), kthread_stop(void *);
extern _Bool kthread_should_stop(void);
extern void msleep(unsigned int);
extern int AUDIO_SetIecOutEncodedType(u32, u32);
extern int sndout_earc_output_type(void *, void *);
extern void _AUDIO_SetSRCFormat(void *, u32, u32, u32, u32, u32, u32);
extern void sndout_connect_output(u32);
extern int _AUDIO_ConnectOutput_FindOutModule(void *, void *, u32);
extern int _AUDIO_ConnectOutput_FindOutCtrlModule(void *, void *, u32);
extern volatile u32 gArcOutModeFormat;
extern u8 gAlsaSndoutOutputInfo[];
extern volatile u32 sndout_earc_state[] __asm__("__logm_fd_alsa_sndout");
extern u32 g_AudArcIecOutEncodedType[], g_AudSpdifIecOutEncodedType[];
extern volatile u8 _gSndOutEarcOnOff;
extern volatile u32 _gMainAudioIndex, gEarcOutputType[], __logm_fd_alsa_sndout, __logm_fd_aud_master;

#define ARC_TYPE (*(volatile u32 *)g_AudArcIecOutEncodedType)

/* Where each LG build keeps what the tests touch (target/legacy-audio, target/legacy-audio-cx). */
#ifdef EARC_CX
#define CONNECT_SITE 0xa0
#define CTRL_SITE 0x27c
#define OUT_SITE 0xb8
#define HBR_WORDS {0x910283e0, 0x2a1903fb, 0x294a9fe6}
#define SRC_SITE 0x64
#define RENDERER_DEVICE 0x1a8
#define INFO_FLAGS 0x22c
#define INFO_ARC_PORT 0x204
#define INFO_ARC_ON 0x1f8
#define INFO_ARC_BYPASS 0x292
#define OUTPUT_TABLE 0x298  /* also the main audio's device */
#define CONNECT_HITS 4  /* the sites of a quiet lease's skip and of LG's connect itself too */
#else
#define CONNECT_SITE 0x94
#define CTRL_SITE 0x22c
#define OUT_SITE 0xc4
#define HBR_WORDS {0x910243e0, 0x2a1903fc, 0x29489fe6}
#define SRC_SITE 0x6c
#define RENDERER_DEVICE 0x1b0
#define INFO_FLAGS 0x294
#define INFO_ARC_PORT 0x26c
#define INFO_ARC_ON 0x260
#define INFO_ARC_BYPASS 0x2fa
#define OUTPUT_TABLE 0x120
#define CONNECT_HITS 2
#endif

static u32 captured_src[9];
static int failures;
static u32 stress_calls, stress_errors;

/* LG's three HBR hook sites and its code there. */
static u32 *const hbr_sites[3] = {(u32 *)sndout_connect_output + CONNECT_SITE / 4,
                                  (u32 *)_AUDIO_ConnectOutput_FindOutCtrlModule + CTRL_SITE / 4,
                                  (u32 *)_AUDIO_ConnectOutput_FindOutModule + OUT_SITE / 4};
static const u32 hbr_words[3] = HBR_WORDS;

/* What LG's code passed to the stubbed functions below. */
static struct { u32 calls, index, type, sub; } lookup;
static struct { void *device; u32 index, output, calls; } connected;
static struct { u32 index, mode; } decoder;
static struct { u32 out, mode, channels, set_channels, rate_in, rate_out, bypass; } es;
static struct { u32 mode, port, channels; } hdmi_setup;  /* of the HDMI input module */
static void *es_device;  /* LG's lookup finds this device */
static u8 device[0x298], output_table[OUTPUT_TABLE];

void *memset(void *target, int value, unsigned long length)
{
    volatile u8 *cursor = target;
    while (length--)
        *cursor++ = (u8)value;
    return target;
}

int harness_imc(u32 command, u32 module, u32 size, const u32 *data)
{
    u32 index;
    (void)module;
    if (command == 0x60050004)
        es.out = data[0];
    if (command == 0x60070004)
        es.mode = data[0];
    if (command == 0x60060004)
        es.channels = data[0];
    if (command == 0x4301000c) {
        hdmi_setup.mode = data[0];
        hdmi_setup.port = data[1];
    }
    if (command == 0x43020004)
        hdmi_setup.channels = data[0];
    if (command == 0x50020020 && size == 32) {
        for (index = 0; index < 8; index++)
            captured_src[index] = data[index];
        captured_src[8]++;
    }
    return 0;
}

int harness_noop(void)
{
    return 0;
}

static void stress_expect(int condition)
{
    if (!condition)
        __atomic_add_fetch(&stress_errors, 1, __ATOMIC_RELAXED);
}

void *harness_lookup(u32 index, u32 type, u32 sub)
{
    lookup.calls++;
    lookup.index = index;
    lookup.type = type;
    lookup.sub = sub;
    stress_expect(index < 2);
    return es_device;
}

#ifdef EARC_CX
/* LG's record of what eARC is connected to, and what it connects without an ES renderer. */
extern u8 _gMasterInfo[];
#define EARC_PORT (*(void *volatile *)(_gMasterInfo + 0x40 + 3 * 64))
#define MAIN_DEVICE (*(void *volatile *)(_gMasterInfo + 0x1f8))
#endif

#ifndef EARC_CX
/* LG's record of what optical is connected to, and what it connects without an ES renderer. */
extern u8 _gMasterInfo[];
#define OPTICAL_PORT (*(void *volatile *)(_gMasterInfo + 0xa8))
#define MIXER_DEVICE (*(void *volatile *)(_gMasterInfo + 0x1f0))

/* The state of the main audio's decoder: 0 unless a test has one. */
static u32 *main_decoder;

void *harness_main_decoder(u32 index)
{
    (void)index;
    return main_decoder;
}
#endif

int harness_connect(void *found, const u32 *request)
{
#ifdef EARC_CX
    EARC_PORT = found;
#endif
#ifndef EARC_CX
    if (request[2] == 2)
        OPTICAL_PORT = found;
#endif
    connected.device = found;
    connected.index = request[1];
    connected.output = request[2];
    connected.calls++;
    return 0;
}

int harness_decoder(u32 index, u32 mode)
{
    decoder.index = index;
    decoder.mode = mode;
    stress_expect(index < 2);
    return 0;
}

int harness_channels(u32 channels, u32 type)
{
    (void)type;
    es.set_channels = channels;
    stress_expect(channels == 2 || channels == 8);
    return 0;
}

int harness_rate(u32 rate_in, u32 rate_out, u32 bypass)
{
    es.rate_in = rate_in;
    es.rate_out = rate_out;
    es.bypass = bypass;
    stress_expect(rate_in == rate_out && (rate_in == 48000 || rate_in == 192000));
    return 0;
}

void *harness_renderer(u32 index)
{
    (void)index;
    return device;
}

#ifdef EARC_CX
extern int AUDIO_ConnectOutputIndex(void *, const u32 *);
extern long KDRV_AUDIO_IoctlMaster(void *, u32, u64);
#define DEVICE_KIND (*(volatile u32 *)(device + 0x290))  /* 2: an ES renderer */
#define ARC_KIND (*(volatile u32 *)(_gMasterInfo + 0x12c))  /* 1: eARC plays an ES renderer */

/* LG's AUDIO_ConnectOutputIndex up to its own parameter check, which ends the call here. */
int harness_connect_params(void *master, void *found, const u32 *request)
{
    stress_expect(master == _gMasterInfo);
    harness_connect(found, request);
    return 1;
}

void *harness_device_info(u32 id)
{
    return id == 0x50000 ? MAIN_DEVICE : device;
}

/* liblxa's disconnect of an ES renderer from eARC (KADP_AUDIO_DisconnectOutput). */
static long disconnect_ioctl(void)
{
    u64 file[32] = {0};
    u32 request[3] = {0x70000, 0, 3};
    return KDRV_AUDIO_IoctlMaster(file, 0x400c4d21, (u64)request);
}

/* The CX connects an ES renderer to eARC only with decoder info: state 0, codec 1, 48 kHz, as LG's
 * DD+ decoder has for the carrier. A player's decoder has input 10, for which LG's
 * sndout_connect_output connects nothing: liblxa connects the ES renderer. */
#define DECODER_INPUT decoder_info[0x18 / 4]
static u32 decoder_info[0x40] = {[0x20 / 4] = 1, [0xd8 / 4] = 48000};
static int decoder_closed;

void *harness_decoder_info(u32 index)
{
    (void)index;
    return decoder_closed ? 0 : decoder_info;
}
#endif

#ifdef EARC_CX
/* LG's AUDIO_DisconnectOutputIndex up to its own parameter check, which ends the call here with
 * nothing sent to the DSP. */
static struct { void *device; u32 index, output, calls; } disconnected;

int harness_disconnect(void *master, void *found, u32 index, u32 output)
{
    stress_expect(master == _gMasterInfo);
    disconnected.device = found;
    disconnected.index = index;
    disconnected.output = output;
    disconnected.calls++;
    EARC_PORT = 0;
    return 1;
}
#endif

static void check(int condition, const char *what)
{
    if (!condition) {
        failures++;
        printk("\0013LEGACY_AUDIO: FAIL %s\n", what);
    }
}

static long open_param(const char *name, int flags)
{
    char path[96] = "/sys/module/earc_route/parameters/";
    u32 index = 0;
    while (path[index])
        index++;
    while (*name)
        path[index++] = *name++;
    return sys_open(path, flags, 0);
}

static u32 param(const char *name)
{
    char buffer[16] = {0};
    u32 index = 0, value = 0;
    long fd = open_param(name, 0), length;
    if (fd < 0)
        return 0xffffffffU;
    length = sys_read(fd, buffer, sizeof buffer - 1);
    sys_close(fd);
    for (index = 0; index < (u32)(length > 0 ? length : 0) && buffer[index] >= '0' && buffer[index] <= '9'; index++)
        value = value * 10 + (u32)(buffer[index] - '0');
    return value;
}

static long set_param(const char *name, const char *value)
{
    long fd = open_param(name, 1), result;
    u64 length = 0;
    if (fd < 0)
        return fd;
    while (value[length])
        length++;
    result = sys_write(fd, value, length);
    sys_close(fd);
    return result;
}

static u32 iec(u32 requested)
{
    AUDIO_SetIecOutEncodedType(3, requested);
    return ARC_TYPE;
}

/* Presets LG's last-applied settings so an unchanged result skips the hardware reconnect. */
static int mix(u32 expected)
{
    volatile u32 *applied = gEarcOutputType + 1;
    u64 request[24] = {0};
    applied[0] = 2; applied[1] = 6; applied[2] = 8; applied[3] = 192000; applied[4] = expected;
    request[9] = 2; request[10] = 6; request[11] = 8; request[12] = 192000; request[13] = 1;
    return sndout_earc_output_type((void *)0, request) ? -1 : (int)request[13];
}

#ifdef EARC_CX
/* LG's handler given st 2, ct, mo; the word LG then has applied, as ct * 2 + mo. */
static u32 word(u32 ct, u32 mo)
{
    volatile u32 *applied = gEarcOutputType + 1;
    u64 request[24] = {0};
    request[9] = 2; request[10] = ct; request[13] = mo;
    sndout_earc_output_type((void *)0, request);
    return applied[0] == 2 && !applied[2] && !applied[3] ? applied[1] * 2 + applied[4] : ~0U;
}

/* A lease on the main audio that starts with the route's 2,5,0,0,0 applied. */
static long hold_lease(void)
{
    long holder = sys_open("/dev/earc_route", 2, 0);
    sys_write(holder, "1", 1);
    word(5, 0);
    return holder;
}

static u32 hold_end(long holder)
{
    volatile u32 *applied = gEarcOutputType + 1;
    sys_close(holder);
    flush_delayed_fput();
    return applied[0] == 2 && !applied[2] && !applied[3] ? applied[1] * 2 + applied[4] : ~0U;
}

/* audiooutputd's PCM word for a DTS track must not reach LG's handler while the lease is held. */
static void hold_tests(void)
{
    long holder;
    u32 holds = param("word_holds");
    _gMainAudioIndex = 0;
    holder = hold_lease();
    check(word(1, 1) == 10 && word(1, 0) == 10 && param("word_holds") - holds == 2, "lease: LG's PCM word is not applied");
    check(hold_end(holder) == 2 && param("lease") == 0, "lease end: LG's handler gets the last PCM word");
    holder = hold_lease();
    check(word(1, 1) == 10 && word(5, 0) == 10 && hold_end(holder) == 3, "lease: the route's own word keeps the held one");
    holder = hold_lease();
    check(word(1, 0) == 10 && word(2, 1) == 4 && hold_end(holder) == 4, "lease: LG's later non-PCM word is applied and stays");
    holder = hold_lease();
    check(hold_end(holder) == 10, "lease end without a held word writes nothing");
    holder = hold_lease();
    _gMainAudioIndex = 1;
    check(word(1, 1) == 3, "lease for renderer 0 while main audio is 1: LG's PCM word applies");
    _gMainAudioIndex = 0;
    check(hold_end(holder) == 3 && word(5, 0) == 10 && word(1, 1) == 3, "no lease: LG's PCM word applies");
}
#endif

static u32 src(u32 device_index, u32 rate, u32 channels, u32 bits)
{
    u8 renderer[512] = {0}, device[256] = {0};
    *(u8 **)(renderer + RENDERER_DEVICE) = device;
#ifndef EARC_CX
    *(u32 *)(renderer + 0x1a8) = 1;
#endif
    *(u32 *)(device + 0x8c) = device_index;
    _AUDIO_SetSRCFormat(renderer, 0x789, rate, channels, bits, 0, 0);
    return captured_src[5] == 192000 && captured_src[6] == 8 && captured_src[7] == 16;
}

/* LG's eARC connect with eARC on, mode 2, MAT and mixing on; returns its arc_bypass byte. What
 * LG's lookup was asked for, connected and told the decoder is in the records above. */
static u32 bypass(void)
{
    volatile u8 *info = gAlsaSndoutOutputInfo;
    volatile u32 *earc = sndout_earc_state;
    *(volatile u32 *)(info + INFO_FLAGS) = 0x20;
    *(volatile u32 *)(info + INFO_ARC_PORT) = 0;
    info[INFO_ARC_ON] = 1;
    info[INFO_ARC_BYPASS] = 0;
    earc[2] = 2; earc[3] = 6; earc[4] = 8; earc[5] = 192000; earc[6] = 1;
    lookup.calls = 0;
    sndout_connect_output(0);
    return info[INFO_ARC_BYPASS];
}

/* LG's eARC connect steps for an ES renderer, device type 7: the es-out, channels and rate it sends. */
static int es_is(u32 out, u32 channels, u32 rate)
{
    memset(&es, 0xff, sizeof es);
    *(u32 *)(device + 128) = 7;
    _AUDIO_ConnectOutput_FindOutModule(0, device, 3);
    _AUDIO_ConnectOutput_FindOutCtrlModule(output_table, device, 3);
    return es.out == out && gArcOutModeFormat == out && es.mode == 0 && es.channels == channels
        && es.set_channels == channels && es.rate_in == rate && es.rate_out == rate && es.bypass == 1;
}

#ifdef EARC_CX
/* A lease with the option q stops eARC and leaves LG's MAT connects out until the lease ends. */
static void quiet_tests(void)
{
    long holder = sys_open("/dev/earc_route", 2, 0);
    u32 skips = param("skips"), starts, calls, stops = disconnected.calls;
    void *source = output_table;
    _gMainAudioIndex = 0;
    EARC_PORT = MAIN_DEVICE = source;
    check(sys_write(holder, "1q", 2) == 2 && param("quiet") == 0 && disconnected.calls == stops && EARC_PORT == source,
          "quiet lease without HBR: eARC left alone");
    set_param("es_ch", "8"); set_param("es_rate", "192000"); set_param("es_out", "1");
    starts = param("es_connects");
    sys_write(holder, "1", 1);
    sys_write(holder, "1\n", 2);
    es_device = 0;
    calls = connected.calls;
    bypass();
    check(param("quiet") == 0 && disconnected.calls == stops && connected.calls == calls + 1 && connected.device == source
          && param("skips") == skips,
          "plain HBR lease: nothing stopped, LG's connect without an ES renderer runs");

    _gMainAudioIndex = 1;
    check(sys_write(holder, "1q", 2) == 2 && param("quiet") == 1 && param("lease") == 1, "quiet lease taken");
    check(disconnected.calls == stops + 1 && disconnected.device == source && disconnected.index == 1
          && disconnected.output == 3 && !EARC_PORT, "quiet lease: LG's disconnect of what eARC played");
    _gMainAudioIndex = 0;
    calls = connected.calls;
    ARC_TYPE = 0;
    check(bypass() == 1 && bypass() == 1 && connected.calls == calls && param("skips") == skips + 2 && param("quiet") == 1 && ARC_TYPE == 6,
          "quiet lease: LG's connects without an ES renderer are left out, its encoded type is set");
    check(es_is(1, 8, 192000) && param("quiet") == 2 && param("es_connects") == starts + 1,
          "quiet lease: the ES renderer's connect goes through");
    es_device = device;
    EARC_PORT = device;
    check(bypass() == 1 && connected.calls == calls && param("skips") == skips + 3 && EARC_PORT == device,
          "quiet lease: LG's connect with the ES renderer is left out too");
    stops = disconnected.calls;
    sys_close(holder);
    flush_delayed_fput();
    check(param("quiet") == 0 && param("lease") == 0 && disconnected.calls == stops + 1 && disconnected.device == device
          && connected.calls == calls + 1 && EARC_PORT == source,
          "quiet lease end, no player, no word held: the lease's connect is stopped, then LG connects its main audio");

    holder = sys_open("/dev/earc_route", 2, 0);
    sys_write(holder, "1q", 2);
    es_device = 0;
    check(param("quiet") == 1 && !EARC_PORT, "quiet lease taken again");
    calls = connected.calls;
    sys_close(holder);
    flush_delayed_fput();
    check(param("quiet") == 0 && connected.calls == calls + 1 && connected.output == 3 && connected.device == source,
          "quiet lease end without a start: LG connects its main audio again");

    _gSndOutEarcOnOff = 0;
    EARC_PORT = source;
    stops = disconnected.calls;
    holder = sys_open("/dev/earc_route", 2, 0);
    sys_write(holder, "1q", 2);
    check(param("quiet") == 0 && disconnected.calls == stops, "quiet lease with eARC off: nothing stopped");
    _gSndOutEarcOnOff = 1;
    sys_close(holder);
    flush_delayed_fput();
    EARC_PORT = MAIN_DEVICE = 0;
    set_param("es_ch", "0"); set_param("es_rate", "0"); set_param("es_out", "0");
}

/* The user switches tracks (#86): LG's word for the next track reaches its handler while the last
 * track's ES renderer is still open and its player's decoder still there. */
static void switch_tests(void)
{
    long holder;
    u32 skips = param("skips"), starts = param("es_connects"), stock = param("es_stock"), calls, stops;
    u32 main_skips, main_connects;
    const u32 connect[7] = {0x70000, 0, 3};
    void *source = output_table;
    _gMainAudioIndex = 0;
    MAIN_DEVICE = source;
    EARC_PORT = es_device = device;
    DECODER_INPUT = 10;
    set_param("es_ch", "8"); set_param("es_rate", "192000"); set_param("es_out", "1");
    calls = connected.calls;
    check(bypass() == 0 && word(1, 0) == 2 && connected.calls == calls, "a player's track: LG's own connect does nothing");

    holder = sys_open("/dev/earc_route", 2, 0);
    sys_write(holder, "1q", 2);
    check(param("quiet") == 1 && !EARC_PORT, "AC-3 to DTS-HD: eARC stopped at the lease");
    check(word(5, 0) == 10 && connected.calls == calls && !EARC_PORT && param("skips") == skips + 1,
          "AC-3 to DTS-HD: the word at arm does not connect the AC-3 track's renderer");
    check(bypass() == 1 && connected.calls == calls && param("quiet") == 1 && param("es_connects") == starts,
          "AC-3 to DTS-HD: eARC still stopped after LG's other calls");
    /* LG's sink then closes the AC-3 track's renderer, whose disconnect connects the main audio. */
    main_skips = param("main_skips"); main_connects = param("main_connects");
    ARC_KIND = 1;
    check(disconnect_ioctl() == 0 && connected.calls == calls && !EARC_PORT && param("quiet") == 1
          && param("main_skips") == main_skips + 1, "AC-3 to DTS-HD: closing the AC-3 renderer does not start eARC as MAT");
    DEVICE_KIND = 2;
    check(AUDIO_ConnectOutputIndex(device, connect) == 0 && connected.calls == ++calls && EARC_PORT == device
          && param("main_skips") == main_skips + 1 && param("main_connects") == main_connects,
          "AC-3 to DTS-HD: the ES renderer's own connect reaches LG's code");
    DEVICE_KIND = 0;
    check(es_is(1, 8, 192000) && param("quiet") == 2 && param("es_connects") == starts + 1,
          "AC-3 to DTS-HD: the player's own connect is the one start");

    EARC_PORT = device;
    stops = disconnected.calls;
    check(word(2, 0) == 4 && connected.calls == calls && EARC_PORT == device && disconnected.calls == stops,
          "DTS-HD to AC-3: LG's word does not start eARC again in the lease's shape");
    sys_close(holder);
    flush_delayed_fput();
    check(param("lease") == 0 && param("quiet") == 0 && disconnected.calls == stops + 1 && disconnected.device == device
          && !EARC_PORT && connected.calls == calls, "DTS-HD to AC-3: the lease's end stops eARC and connects nothing");
    check(es_is(0, 2, 48000) && param("es_connects") == starts + 1 && param("es_stock") == stock + 1,
          "DTS-HD to AC-3: the player's own connect has LG's settings and is counted");
    check(disconnect_ioctl() == 0 && connected.calls == ++calls && EARC_PORT == source && param("main_connects") == main_connects,
          "no lease: LG's disconnect connects its main audio");
    EARC_PORT = 0;

    /* The lease can also end after LG's decoder closed: a main audio start here would come right
     * before the next track's. */
    holder = sys_open("/dev/earc_route", 2, 0);
    sys_write(holder, "1q", 2);
    es_is(1, 8, 192000);
    EARC_PORT = device;
    check(disconnect_ioctl() == 0 && connected.calls == ++calls && EARC_PORT == source
          && param("main_connects") == main_connects + 1 && param("main_skips") == main_skips + 1,
          "quiet lease, eARC already started: LG's main audio connects as before and is counted");
    EARC_PORT = device;
    word(2, 0);
    decoder_closed = 1;
    stops = disconnected.calls;
    sys_close(holder);
    flush_delayed_fput();
    check(disconnected.calls == stops + 1 && !EARC_PORT && connected.calls == calls && param("quiet") == 0,
          "DTS-HD to AC-3, decoder closed first: eARC stopped, nothing connected");
    decoder_closed = 0;

    /* The player closes with LG's PCM word held: LG's handler connects its main audio, which stays. */
    holder = sys_open("/dev/earc_route", 2, 0);
    sys_write(holder, "1q", 2);
    es_is(1, 8, 192000);
    EARC_PORT = device;
    check(param("quiet") == 2 && word(5, 0) == 10 && word(1, 0) == 10 && EARC_PORT == device, "player closes: PCM word held");
    DECODER_INPUT = 0;
    es_device = 0;
    stops = disconnected.calls;
    sys_close(holder);
    flush_delayed_fput();
    check(disconnected.calls == stops + 1 && disconnected.device == device && connected.calls == calls + 1
          && EARC_PORT == source && param("quiet") == 0, "player closes: eARC stopped once, then LG's main audio connected");

    EARC_PORT = MAIN_DEVICE = 0;
    ARC_KIND = 0;
    set_param("es_ch", "0"); set_param("es_rate", "0"); set_param("es_out", "0");
}
#endif

static int hbr_sites_are(int brk)
{
    u32 index, held = 0;
    for (index = 0; index < 3; index++)
        held += *(volatile u32 *)hbr_sites[index] == (brk ? 0xd4298620 : hbr_words[index]);
    return held == 3;
}

/* Hammers the three hooked LG functions (kinds 0 to 2) or the three HBR ones (3 to 5) while the
 * lease toggles, from several CPUs. */
static int stress_worker(void *argument)
{
    u64 request[24];
    u32 index, kind = (u32)(u64)argument;
    while (!kthread_should_stop()) {
        for (index = 0; index < 64; index++) {
            if (kind == 0) {
                AUDIO_SetIecOutEncodedType(3, 0);
                if (ARC_TYPE != 0 && ARC_TYPE != 6)
                    __atomic_add_fetch(&stress_errors, 1, __ATOMIC_RELAXED);
            } else if (kind == 1) {
                memset(request, 0, sizeof request);
                request[9] = 9;
                if (sndout_earc_output_type((void *)0, request) != -1)
                    __atomic_add_fetch(&stress_errors, 1, __ATOMIC_RELAXED);
            } else if (kind == 2) {
                u8 renderer[512], device[256];
                memset(renderer, 0, sizeof renderer);
                memset(device, 0, sizeof device);
                *(u8 **)(renderer + RENDERER_DEVICE) = device;
                _AUDIO_SetSRCFormat(renderer, 0x789, 48000, 2, 16, 0, 0);
            } else if (kind == 3) {
                _AUDIO_ConnectOutput_FindOutModule(0, device, 3);
            } else if (kind == 4) {
                _AUDIO_ConnectOutput_FindOutCtrlModule(output_table, device, 3);
            } else {
                bypass();
            }
            __atomic_add_fetch(&stress_calls, 1, __ATOMIC_RELAXED);
        }
        msleep(1);
    }
    return 0;
}

static void stress_test(long holder, u32 kind)
{
    void *workers[3];
    u32 index, round, toggle, started = 0, hits_before = param("hits");
    stress_calls = stress_errors = 0;
    for (index = 0; index < 3; index++) {
        workers[index] = kthread_create_on_node(stress_worker, (void *)(u64)(kind + index), -1, "earc-stress-%u", index);
        if ((u64)workers[index] >= ~4094UL)
            break;
        wake_up_process(workers[index]);
        started++;
    }
    for (round = 0; round < 40; round++) {
        if (kind)
            set_param("es_ch", round & 2 ? "0" : "8");
        /* HBR: enough toggles to release the lease inside a connect. */
        for (toggle = 0; toggle < (kind ? 10000 : 1); toggle++)
            sys_write(holder, (round + toggle) & 1 ? "0" : "1", 1);
        msleep(5);
    }
    for (index = 0; index < started; index++)
        kthread_stop(workers[index]);
    sys_write(holder, "0", 1);
    printk("\0016LEGACY_AUDIO: stress workers=%u calls=%u errors=%u hits=%u\n", started, stress_calls,
           stress_errors, param("hits") - hits_before);
    if (kind)
        check(started == 3 && stress_calls > 1000 && !stress_errors && param("hits") != hits_before,
              "concurrent HBR calls across lease toggles, arming and removal");
    else
        check(started == 3 && stress_calls > 3000 && !stress_errors && param("hits") - hits_before >= stress_calls,
              "concurrent hooked calls across lease toggles");
}

/* No es_* set: LG's code at the HBR sites, and a lease changes nothing there. */
static void hbr_off_tests(long holder)
{
    u32 hits, overrides, taken, lookups;
    check(hbr_sites_are(0), "HBR off: LG's code at the three HBR sites");
    es_device = device;
    _gMainAudioIndex = 0;
    check(sys_write(holder, "1", 1) == 1, "HBR off: lease taken");
    hits = param("hits"); overrides = param("overrides");
    taken = bypass(); lookups = lookup.calls;
    printk("\0016LEGACY_AUDIO: HBR off connect: arc_bypass=%u lookups=%u connected=%u output=%u decoder=%u hits+%u overrides+%u\n",
           taken, lookups, connected.index, connected.output, decoder.mode, param("hits") - hits,
           param("overrides") - overrides);
    check(taken == 0 && lookups == 0 && connected.device != device && connected.index == 0 && param("hits") - hits == 1,
          "HBR off: lease leaves LG's eARC connect on the main audio");
    hits = param("hits");
    check(es_is(0, 2, 48000) && param("hits") == hits, "HBR off: lease leaves LG's PCM, 2 channels, 48 kHz");
    _gMainAudioIndex = 1;
    check(iec(0) == 0, "HBR off: lease for renderer 0 ignored while main audio is 1");
    _gMainAudioIndex = 0;
    sys_write(holder, "0", 1);
}

/* es_ch=8, es_rate=192000, es_out=1: the leased renderer is eARC's source, 8 channels at 192 kHz. */
static void hbr_on_tests(long holder)
{
    void *address = (u32 *)_AUDIO_ConnectOutput_FindOutModule + 4;
    u32 original = *(volatile u32 *)address, changed = 0xd503201f, hits, overrides, lease;
    get_online_cpus();
    aarch64_insn_patch_text(&address, &changed, 1);
    put_online_cpus();
    check(set_param("es_ch", "8") == -19 && param("es_ch") == 0 && hbr_sites_are(0), "HBR refused on modified LG code");
    get_online_cpus();
    aarch64_insn_patch_text(&address, &original, 1);
    put_online_cpus();
    check(set_param("es_ch", "x") == -22 && hbr_sites_are(0), "HBR: invalid value rejected");
    check(set_param("es_ch", "8") == 1 && hbr_sites_are(1), "HBR: the first es_* arms its hooks");
    check(set_param("es_rate", "192000") == 6 && set_param("es_out", "1") == 1 && param("es_ch") == 8
          && param("es_rate") == 192000 && param("es_out") == 1, "HBR: es_ch, es_rate, es_out set");
    _gMainAudioIndex = 1;
    check(bypass() == 0 && lookup.calls == 0 && iec(0) == 0 && es_is(0, 2, 48000), "HBR, no lease: LG's behaviour");
    for (lease = 1; lease <= 2; lease++) {
        _gMainAudioIndex = 2 - lease;  /* never the leased renderer */
        sys_write(holder, lease == 1 ? "1" : "2", 1);
        check(iec(0) == 6 && mix(1) == 1, "HBR: any lease keeps the HBR type, mixing untouched");
        hits = param("hits"); overrides = param("overrides");
        memset(&decoder, 0xff, sizeof decoder);
        check(bypass() == 1 && lookup.calls == 1 && lookup.index == lease - 1 && lookup.type == 7 && lookup.sub == 2,
              "HBR: LG's bypass branch looks up the leased ES renderer");
        check(connected.device == device && connected.index == lease - 1 && connected.output == 3
              && decoder.index == lease - 1 && decoder.mode == 0 && ARC_TYPE == 6,
              "HBR: the leased renderer is connected to eARC as MAT");
        printk("\0016LEGACY_AUDIO: HBR connect: lease=%u lookup=%u connected=%u hits+%u overrides+%u\n", lease,
               lookup.index, connected.index, param("hits") - hits, param("overrides") - overrides);
        check(param("hits") - hits == CONNECT_HITS && param("overrides") - overrides == 2, "HBR: connect counted");
        hits = param("hits"); overrides = param("overrides");
        check(es_is(1, 8, 192000), "HBR: ES, 8 channels, 192 kHz");
        check(param("hits") - hits == 2 && param("overrides") - overrides == 2, "HBR: ES settings counted");
    }
    es_device = 0;
    check(bypass() == 0 && lookup.calls == 1, "HBR: no ES renderer falls to LG's default device, none here");
    _gSndOutEarcOnOff = 0;
    check(iec(0) == 0, "HBR: eARC off keeps the stock type");
    _gSndOutEarcOnOff = 1;
    check(set_param("enabled", "0") == 1 && iec(0) == 0 && bypass() == 0 && lookup.calls == 0 && es_is(0, 2, 48000),
          "HBR: enabled=0 is LG's behaviour");
    check(set_param("enabled", "1") == 1 && set_param("es_rate", "0") == 1 && es_is(1, 8, 48000), "HBR: es_rate=0 is LG's rate");
    check(set_param("es_out", "0") == 1 && es_is(0, 8, 48000) && hbr_sites_are(1), "HBR: es_out=0 is LG's output");
    check(set_param("es_ch", "0") == 1 && hbr_sites_are(0), "HBR: all 0 removes the hooks");
    sys_write(holder, "0", 1);
}

#ifndef EARC_CX
#include "harness-hdmi.h"
#include "harness-hold.h"
#include "harness-optical.h"
#endif

static void policy_tests(void)
{
    long first, second;
    u32 sites[3];
    first = sys_open("/dev/earc_route", 2, 0);
    second = sys_open("/dev/earc_route", 2, 0);
    check(first >= 0 && second >= 0, "real /dev/earc_route opens");
    _gSndOutEarcOnOff = 1;
    _gMainAudioIndex = 0;
    check(iec(0) == 0 && mix(1) == 1 && !src(0, 192000, 8, 16), "no lease: stock PCM, mixing, 48k/32 converter");

    check(sys_write(first, "1", 1) == 1 && param("lease") == 1, "lease 1 taken");
    check(iec(0) == 6, "lease on main 0: eARC encoded type forced to HBR(6)");
    check(iec(1) == 6, "lease on main 0: DD request also forced to HBR");
    check(mix(0) == 0, "lease: LG eARC mix flag cleared");
    check(src(0, 192000, 8, 16), "lease: converter kept at 192k/8ch/16bit");
    check(!src(1, 192000, 8, 16), "lease: other renderer converter untouched");
    check(!src(0, 48000, 2, 16), "lease: stereo 48k converter untouched");
    AUDIO_SetIecOutEncodedType(2, 1);
    check(*(volatile u32 *)g_AudSpdifIecOutEncodedType == 1 && ARC_TYPE == 6, "optical port untouched");
    _gMainAudioIndex = 1;
    check(iec(0) == 0 && mix(1) == 1, "lease for renderer 0 ignored while main audio is 1");
    _gMainAudioIndex = 0;
    _gSndOutEarcOnOff = 0;
    check(iec(0) == 0, "eARC off: stock type kept");
    _gSndOutEarcOnOff = 1;
    check(sys_write(first, "9", 1) == -22 && sys_write(first, "", 0) == -22
          && sys_write(first, "111", 3) == -22 && param("lease") == 1, "invalid lease writes rejected");

    check(set_param("enabled", "0") == 1 && iec(0) == 0 && mix(1) == 1 && !src(0, 192000, 8, 16), "enabled=0: full stock behaviour");
    check(set_param("enabled", "1") == 1 && iec(0) == 6, "enabled=1: policy back");

    check(sys_write(second, "2", 1) == 1 && param("lease") == 2, "second holder takes lease 2");
    _gMainAudioIndex = 1;
    check(iec(0) == 6 && src(1, 192000, 8, 16), "lease 2 routes renderer 1");
    sys_close(first);
    flush_delayed_fput();
    check(param("lease") == 2 && iec(0) == 6, "stale holder close keeps new lease");
    sys_close(second);
    flush_delayed_fput();
    check(param("lease") == 0 && iec(0) == 0 && mix(1) == 1, "owner close releases lease and restores stock");
    _gMainAudioIndex = 0;
    first = sys_open("/dev/earc_route", 2, 0);
    hbr_off_tests(first);
    printk("\0016LEGACY_AUDIO: HBR off counters hits=%u overrides=%u mix_clears=%u src_fixes=%u\n",
           param("hits"), param("overrides"), param("mix_clears"), param("src_fixes"));
    stress_test(first, 0);
    hbr_on_tests(first);
    hbr_off_tests(first);
    es_device = device;
    stress_test(first, 3);
    set_param("es_ch", "0");
    hbr_off_tests(first);
    sys_close(first);
    flush_delayed_fput();

#ifdef EARC_CX
    hold_tests();
    quiet_tests();
    switch_tests();
#else
    hdmi_tests();
    false_format_tests();
    optical_tests();
#endif
    check(sys_delete_module("earc_route", 0) == -16, "rmmod refused: module is permanent (no exit)");
    check(sys_init_module(real_module, real_module_end - real_module, "") == -17, "second load refused");
    sites[0] = *(volatile u32 *)((u32 *)AUDIO_SetIecOutEncodedType);
    sites[1] = *(volatile u32 *)((u32 *)sndout_earc_output_type);
    sites[2] = *(volatile u32 *)(((u32 *)_AUDIO_SetSRCFormat) + SRC_SITE / 4);
    check(sites[0] == 0xd4298620 && sites[1] == 0xd4298620 && sites[2] == 0xd4298620, "three BRK sites armed");
    printk("\0016LEGACY_AUDIO: counters hits=%u overrides=%u mix_clears=%u src_fixes=%u\n",
           param("hits"), param("overrides"), param("mix_clears"), param("src_fixes"));
    check(param("overrides") >= 4 && param("mix_clears") >= 1 && param("src_fixes") >= 2, "counters advanced");
}

static int refusal_test(void)
{
    void *address = ((u32 *)sndout_earc_output_type) + 4;
    u32 original = *(volatile u32 *)address, changed = 0xd503201f;
    long result;
    get_online_cpus();
    aarch64_insn_patch_text(&address, &changed, 1);
    put_online_cpus();
    result = sys_init_module(real_module, real_module_end - real_module, "");
    get_online_cpus();
    aarch64_insn_patch_text(&address, &original, 1);
    put_online_cpus();
    printk("\0016LEGACY_AUDIO: refusal on modified LG code result=%ld expected=-19\n", result);
    return result == -19 && *(volatile u32 *)address == original;
}

__attribute__((section(".text.entry"))) int harness_entry(void)
{
    u64 stack, saved;
    volatile u64 *limit;
    long result;
    for (volatile u8 *cursor = harness_bss_start; cursor < harness_bss_end; cursor++)
        *cursor = 0;
    __asm__ volatile("mov %0, sp" : "=r"(stack));
    limit = (volatile u64 *)((stack & ~16383UL) + 8);
    saved = *limit;
    *limit = ~0UL;
    __logm_fd_alsa_sndout = 0;
    __logm_fd_aud_master = 0;
    check(iec(1) == 1, "before load: stock DD type kept");
    sys_mkdir("/dev", 0755);
    check(sys_mount("devtmpfs", "/dev", "devtmpfs", 0, 0) == 0, "mount devtmpfs");
    sys_mkdir("/sys", 0755);
    check(sys_mount("sysfs", "/sys", "sysfs", 0, 0) == 0, "mount sysfs");
    printk("\0016LEGACY_AUDIO: loading the real earc_route-4.4.ko through sys_init_module\n");
    check(refusal_test(), "fingerprint refusal");
    check(sys_init_module(real_module, real_module_end - real_module, "es_ch=8") == -16, "es_* refused as a load parameter");
    result = sys_init_module(real_module, real_module_end - real_module, "");
    printk("\0016LEGACY_AUDIO: load result=%ld\n", result);
    check(result == 0, "real module loads");
    if (!result)
        policy_tests();
    *limit = saved;
    printk("\0016LEGACY_AUDIO: %s failures=%d\n", failures ? "FAIL" : "PASS", failures);
    __asm__ volatile("movz x0, #0x8\nmovk x0, #0x8400, lsl #16\nhvc #0" ::: "x0", "memory");
    for (;;)
        __asm__ volatile("wfe");
}
