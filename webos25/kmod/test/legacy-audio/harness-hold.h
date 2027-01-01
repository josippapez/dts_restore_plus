/* SPDX-License-Identifier: GPL-2.0-only */
/* harness.c's tests of target/legacy-audio/hold.h: LG's two receiver hook sites, run with the
 * registers LG's code has there. */
extern int HDMI21_HAL_Rx_Check_CSDIrq(void), HDMI21_HAL_Rx_Get_AudioType(void);
extern int on_each_cpu(void (*)(void *), void *, int);
#define HOLD_IRQ_SITE ((u32 *)HDMI21_HAL_Rx_Check_CSDIrq + 0x160 / 4)
#define HOLD_POLL_SITE ((u32 *)HDMI21_HAL_Rx_Get_AudioType + 0xa4 / 4)

/* Runs the instruction at site with x0 and x19 to x28 from r and puts them, and x2, back there; the
 * next instruction branches to the return label. */
extern void harness_regs(u64 site, u64 *r);
extern u8 harness_regs_return[];
__asm__(".pushsection .text\n.balign 4\n.global harness_regs\nharness_regs:\n"
        "stp x29, x30, [sp, #-112]!\nstp x19, x20, [sp, #16]\nstp x21, x22, [sp, #32]\nstp x23, x24, [sp, #48]\n"
        "stp x25, x26, [sp, #64]\nstp x27, x28, [sp, #80]\nstr x1, [sp, #96]\nmov x16, x0\n"
        "ldp x19, x20, [x1, #152]\nldp x21, x22, [x1, #168]\nldp x23, x24, [x1, #184]\nldp x25, x26, [x1, #200]\n"
        "ldp x27, x28, [x1, #216]\nldr x0, [x1]\nbr x16\n"
        ".global harness_regs_return\nharness_regs_return:\nldr x1, [sp, #96]\n"
        "stp x19, x20, [x1, #152]\nstp x21, x22, [x1, #168]\nstp x23, x24, [x1, #184]\nstp x25, x26, [x1, #200]\n"
        "stp x27, x28, [x1, #216]\nstr x0, [x1]\nstr x2, [x1, #16]\n"
        "ldp x19, x20, [sp, #16]\nldp x21, x22, [sp, #32]\nldp x23, x24, [sp, #48]\nldp x25, x26, [sp, #64]\n"
        "ldp x27, x28, [sp, #80]\nldp x29, x30, [sp], #112\nret\n.popsection\n");

/* Channel status byte 0, and the words after a burst's preamble. */
enum { ST_PCM = 0, ST_DATA = 2, W_AC3 = 1, W_PAUSE = 3, W_DTS = 0x0b, W_HD = 0x411, W_MAT = 0x16, W_FAKE = 0x4978, W_ERROR = 0xbd };
struct detected { u32 status, format, path_status, path_format; };

/* What LG goes on with after a reading in the interrupt (irq) or the poll. */
static struct detected detect(int irq, u32 port, u32 hbr, u32 status, u32 format, u32 path_status, u32 path_format)
{
    static u8 s[0xea8];  /* only +4 and +0xea6 are read; the stress test gives all callers the same */
    u64 r[31] = {0};
    struct detected out;
    *(volatile u32 *)(s + 4) = port;
    *(volatile u8 *)(s + 0xea6) = (u8)hbr;
    r[irq ? 20 : 19] = (u64)s;
    r[irq ? 23 : 25] = status;
    r[0] = r[irq ? 24 : 26] = format;
    r[28] = path_status;
    r[27] = path_format;
    harness_regs((u64)(irq ? HOLD_IRQ_SITE : HOLD_POLL_SITE), r);
    out.status = (u32)r[irq ? 23 : 25];
    out.format = (u32)r[0];
    out.path_status = (u32)r[28];
    out.path_format = (u32)r[27];
    /* both copies agree, and LG's replaced instruction ran on the new value */
    stress_expect(r[irq ? 24 : 26] == r[0] && (irq ? r[25] == (r[0] & 0x80) : r[2] == hbr));
    return out;
}

static u32 top(int irq, u32 status, u32 format)
{
    return detect(irq, 3, 1, status, format, 0x55, 0x66).format;
}

static u32 path(u32 status, u32 format)
{
    return detect(0, 3, 0, status, format, status, format).path_format;
}

static int hold_sites_are(int brk)
{
    return *(volatile u32 *)HOLD_IRQ_SITE == (brk ? 0xd4298620 : 0x12190019)
        && *(volatile u32 *)HOLD_POLL_SITE == (brk ? 0xd4298620 : 0x397a9a62);
}

/* In a hard interrupt on every other CPU, with interrupts off on this one. */
static void hold_interrupt(void *unused)
{
    u32 index, format;
    (void)unused;
    for (index = 0; index < 32; index++) {
        format = top(1, ST_DATA, index & 7 ? W_HD : W_FAKE);
        stress_expect(format == W_HD || (format == W_FAKE && !(index & 7)));
        __atomic_add_fetch(&stress_calls, 1, __ATOMIC_RELAXED);
    }
}

static int hold_worker(void *unused)
{
    u32 format;
    (void)unused;
    while (!kthread_should_stop()) {
        format = top(0, ST_DATA, W_HD);
        stress_expect(format == W_HD || format == W_FAKE);
        msleep(1);
    }
    return 0;
}

/* AC-3, AC-3 with a bsmod, a pause, DTS types I to III, DTS-HD with two periods, E-AC-3, MAT */
static const u32 unmarked[] = {W_AC3, 0x701, W_PAUSE, W_DTS, 0x0c, 0x0d, 0x311, W_HD, 0x15, W_MAT};

static void false_format_tests(void)
{
    u32 originals[2] = {HOLD_IRQ_SITE[1], HOLD_POLL_SITE[1]}, words[2], holds, passed, pcm, index;
    struct detected got;
    void *worker;
    words[0] = 0x14000000U | (u32)((((s64)(harness_regs_return - (u8 *)(HOLD_IRQ_SITE + 1))) >> 2) & 0x3ffffff);
    words[1] = 0x14000000U | (u32)((((s64)(harness_regs_return - (u8 *)(HOLD_POLL_SITE + 1))) >> 2) & 0x3ffffff);
    check(hold_sites_are(0) && param("hdmi_hold_ms") == 0, "hold: off, and LG's code while HDMI is off");
    stress_errors = 0;
    connect(0, 8);
    check(set_param("hdmi", "1") == 1, "hold: HDMI on");
    patch(HOLD_IRQ_SITE + 1, &words[0], 1);
    patch(HOLD_POLL_SITE + 1, &words[1], 1);
    check(hold_sites_are(1), "hold: armed with HDMI");
    top(0, ST_DATA, W_HD);
    check(top(1, ST_DATA, W_FAKE) == W_FAKE && top(0, ST_PCM, W_FAKE) == W_FAKE && !param("hdmi_holds") && !param("hdmi_pcm_holds"),
          "hold: off by default, as LG made it");
    check(set_param("hdmi_hold_ms", "150") == 3, "hold: on");

    holds = param("hdmi_holds"); passed = param("hdmi_hold_passed"); pcm = param("hdmi_pcm_holds");
    check(top(0, ST_DATA, W_HD) == W_HD && top(1, ST_DATA, W_HD) == W_HD, "DTS-HD read as it is");
    check(top(1, ST_DATA, W_FAKE) == W_HD && top(0, ST_DATA, W_FAKE) == W_HD && top(1, ST_DATA, W_ERROR) == W_HD
          && param("hdmi_holds") - holds == 1, "false format in DTS-HD: held in the interrupt and the poll, one event");
    check(top(0, ST_DATA, W_HD) == W_HD && param("hdmi_hold_passed") == passed, "DTS-HD back: the hold ends");
    msleep(200);
    check(top(1, ST_DATA, W_FAKE) == W_HD && param("hdmi_holds") - holds == 2, "the next false format is held for its own time");
    top(0, ST_DATA, W_HD);

    got = detect(0, 3, 1, ST_DATA | 4, W_MAT, 0x55, 0x66);
    check(got.format == W_HD && got.status == ST_DATA && got.path_status == 0x55 && got.path_format == 0x66,
          "HBR: the other detector is left alone");
    msleep(100);
    check(top(0, ST_DATA, W_MAT) == W_HD, "TrueHD after DTS-HD: still held at 100 ms");
    msleep(80);
    check(top(0, ST_DATA, W_MAT) == W_MAT && param("hdmi_hold_passed") - passed == 1 && top(1, ST_DATA, W_MAT) == W_MAT,
          "TrueHD after DTS-HD: passed on after 150 ms, and stays");
    check(top(0, ST_DATA, W_FAKE) == W_MAT, "false format in TrueHD: held");
    check(top(0, ST_PCM, 0) == 0 && top(0, ST_DATA, W_HD) == W_HD, "a stop and a start through PCM pass at once");

    check(top(1, ST_PCM, W_ERROR) == 0 && top(0, ST_PCM, W_FAKE) == 0 && param("hdmi_pcm_holds") - pcm == 1,
          "a sample read as a format in PCM is not one");
    msleep(300);
    check(top(0, ST_PCM, W_FAKE) == 0 && top(0, ST_PCM, 0) == 0 && param("hdmi_pcm_holds") - pcm == 1, "in PCM it is held for good");
    for (index = got.status = 0; index < 0x10000; index++) {
        got.format = path(ST_PCM, index);
        if (index && got.format == index)
            got.status++;
        path(ST_PCM, 0);
    }
    check(got.status == 56, "in PCM 56 of all 65535 formats pass");
    for (index = 0; index < sizeof(unmarked) / sizeof(*unmarked); index++) {
        check(path(ST_PCM, unmarked[index]) == unmarked[index] && top(1, ST_PCM, unmarked[index]) == unmarked[index],
              "a stream marked as PCM is LG's to find");
        check(path(ST_PCM, W_FAKE) == unmarked[index] && top(1, ST_PCM, W_ERROR) == unmarked[index], "and false formats in it are held");
        check(path(ST_PCM, unmarked[index]) == unmarked[index] && path(ST_PCM, 0) == 0 && top(1, ST_PCM, 0) == 0, "until it stops");
    }
    path(ST_PCM, W_AC3);
    path(ST_DATA, W_DTS);
    check(path(ST_PCM, W_FAKE) == 0, "after a marked stream PCM starts from no format");

    check(path(ST_DATA, W_AC3) == W_AC3 && path(ST_DATA, W_DTS) == W_AC3 && path(ST_DATA, W_AC3) == W_AC3, "AC-3: held on the other detector");
    check(path(ST_PCM, 0) == 0 && path(ST_DATA, W_DTS) == W_DTS && path(ST_DATA, W_FAKE) == W_DTS, "DTS: the same");
    path(ST_PCM, 0);
    check(path(ST_DATA, W_PAUSE) == W_PAUSE && path(ST_DATA, W_AC3) == W_AC3, "from a pause burst to a format: at once");

    path(ST_PCM, 0);
    top(0, ST_DATA, W_HD);
    holds = param("hdmi_holds");
    got = detect(1, 1, 1, ST_DATA, W_AC3, 0, 0);
    check(got.format == W_AC3 && detect(1, 1, 1, ST_DATA, W_FAKE, 0, 0).format == W_FAKE
          && detect(0, 1, 0, ST_PCM, W_AC3, ST_PCM, W_AC3).path_format == W_AC3 && param("hdmi_holds") == holds, "another input is LG's");
    check(set_param("hdmi_hold_ms", "0") == 1 && top(1, ST_DATA, W_FAKE) == W_FAKE && top(0, ST_PCM, W_AC3) == W_AC3,
          "hdmi_hold_ms=0 is LG's behaviour");
    set_param("hdmi_hold_ms", "150");
    top(0, ST_DATA, W_HD);
    set_param("enabled", "0");
    check(top(1, ST_DATA, W_FAKE) == W_FAKE, "enabled=0 is LG's behaviour");
    set_param("enabled", "1");
    check(!stress_errors, "LG's replaced instructions run on the held value");

    stress_calls = 0;
    top(0, ST_DATA, W_HD);
    worker = kthread_create_on_node(hold_worker, 0, -1, "hold-stress");
    wake_up_process(worker);
    for (index = 0; index < 60; index++) {
        on_each_cpu(hold_interrupt, 0, 1);
        if (index % 6 == 5)
            check(set_param("hdmi", index % 12 == 5 ? "3" : "1") == 1, "hold: input changed under load");
        msleep(5);
    }
    kthread_stop(worker);
    printk("\0016LEGACY_AUDIO: hold stress calls=%u errors=%u\n", stress_calls, stress_errors);
    check(stress_calls >= 1920 && !stress_errors, "hard interrupts on every CPU while the input changes");

    check(set_param("hdmi", "0") == 1 && hold_sites_are(0) && top(1, ST_DATA, W_FAKE) == W_FAKE && top(0, ST_PCM, W_AC3) == W_AC3,
          "HDMI off removes the hooks");
    patch(HOLD_IRQ_SITE + 1, &originals[0], 1);
    patch(HOLD_POLL_SITE + 1, &originals[1], 1);
}
