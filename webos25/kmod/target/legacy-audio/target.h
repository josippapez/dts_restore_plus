/* SPDX-License-Identifier: GPL-2.0-only */
/* LG's old AUDIO_* driver on webOS 6 (kernel 4.4.84-229: C1, W21K and other 2021 models).
 * No address is built in: each function comes from kallsyms and must have the analysed
 * shape (core/code.h), and the data the hooks read is derived from LG's own code. */
#ifndef EARC_TARGET_LEGACY_AUDIO_H
#define EARC_TARGET_LEGACY_AUDIO_H

/* X(name, instructions, shape, alt). The kernel's own break-hook and patching code first.
 * shape is 03.53.31's and 03.53.45's; alt is a C1 on webOS 6.4.0 (kernel built 20 Nov 2024),
 * where these two differ and every other function and hook site is the same. */
#define EARC_FUNCTIONS(X) \
    X(brk_handler, 48, 0xf9b3ebae, 0) \
    X(register_break_hook, 22, 0x1b85b958, 0) \
    X(unregister_break_hook, 22, 0xa9f2f344, 0) \
    X(aarch64_insn_patch_text, 48, 0x5b32365f, 0) \
    X(__aarch64_insn_write, 68, 0x2b0c4fa9, 0) \
    X(AUDIO_SetIecOutEncodedType, 76, 0x1807a087, 0x04c0a642) \
    X(sndout_earc_output_type, 98, 0x2e09f863, 0) \
    X(_AUDIO_SetSRCFormat, 64, 0x126d7054, 0) \
    X(sndout_earc_onoff, 62, 0xfcee5c03, 0) \
    X(AUDIO_GetMainAudioIndex, 22, 0x5e81df6b, 0xec747d8b) \
    X(sndout_connect_output, 246, 0x5f1b9283, 0) \
    X(_arc_connect_output, 224, 0x757c904c, 0) \
    X(_AUDIO_ConnectRenderer, 190, 0xfbd15345, 0) \
    X(_AUDIO_ConnectOutput_FindOutCtrlModule, 290, 0x6d51cac6, 0) \
    X(_AUDIO_ConnectOutput_FindConnectModule, 508, 0x4d33bae8, 0) \
    X(_AUDIO_ConnectOutput_FindOutModule, 352, 0x47d00ffc, 0) \
    X(decoder_hdmi_audiomode_get, 292, 0x326b3096, 0) \
    X(decoder_config, 580, 0x377f23a1, 0) \
    X(MIXED_IP_AUDIO_SetEarcOutputFormat, 152, 0xd0b1de00, 0) \
    X(decoder_connect, 112, 0x0b147202, 0) \
    X(aud_log_default, 118, 0xe2c3a844, 0) \
    X(HDMI21_HAL_Rx_Check_CSDIrq, 354, 0xa3965c16, 0) \
    X(HDMI21_HAL_Rx_Get_AudioType, 862, 0xcf961bc5, 0) \
    X(_spdif_connect_output, 218, 0x2d78bf77, 0) \
    X(sndout_spdif_output_type, 88, 0x7d4b36a1, 0) \
    X(_ConnectOutputIndex, 352, 0xb0157a19, 0) \
    X(_AUDIO_SetDecoderParam_Input, 200, 0x64045f44, 0) \
    X(KDRV_AUDIO_SetHDMIOutputDataDrop, 82, 0x29f754ab, 0)
#include "../../core/code.h"

/* From these on, functions are checked and hooks armed only while HBR is configured: the load
 * neither needs nor touches them. */
enum { EARC_HBR_FUNCTION = EF__AUDIO_ConnectOutput_FindOutModule, EARC_HBR_HOOK = 3 };
/* And from these on, only while the parameter hdmi names an input (hdmi.h). */
enum { EARC_HDMI_FUNCTION = EF_decoder_hdmi_audiomode_get, EARC_HDMI_HOOK = 6 };
#define EARC_TARGET_HDMI "../target/legacy-audio/hdmi.h"
/* And these only while the parameter hdmi_optical is 1 (optical.h): another build refuses that one alone. */
enum { EARC_OPTICAL_FUNCTION = EF__spdif_connect_output, EARC_OPTICAL_HOOK = 12 };

/* Encoded types: 3 = ARC port; 6 = MAT, LG's HBR passthrough. The shapes pin these values
 * and offsets: renderer + 0x1b0 = device and device + 0x8c = index (_AUDIO_ConnectRenderer),
 * request + 0x68 = mix flag, and _AUDIO_SetSRCFormat's format at sp + 0x40. */
static const struct earc_hook earc_hooks[] = {
    /* AUDIO_SetIecOutEncodedType(port, type): eARC carries the leased stream as HBR. */
    {EF_AUDIO_SetIecOutEncodedType, 0, 0xa9bd7bfd, WHEN_EARC_PORT(0, 3), SET_REG(1, 6)},
    /* sndout_earc_output_type(kcontrol, request): clear LG's eARC mix flag. */
    {EF_sndout_earc_output_type, 0, 0xd10203ff, WHEN_LEASE(), CLEAR_U64(1, 0x68)},
    /* _AUDIO_SetSRCFormat before its output defaults: x19 = renderer. */
    {EF__AUDIO_SetSRCFormat, 0x6c, 0x52800400, WHEN_LEASE_DEVICE(19, 0x1b0, 0x8c), CARRIER(0x40)},
    /* HBR, EARC_HBR_HOOK on. sndout_connect_output (LG's inlined _earc_connect_output) at `add x0,
     * sp, #0x90`, before it asks for the main audio: the carrier plays on the leased renderer, not
     * on the main decoder, which has no decoder info then (should_connect 0). Take LG's own bypass
     * branch at its device lookup (+0x2c4: AUDIO_RM_GetDeviceIndex(renderer, 7, 2) with 7 = ES
     * renderer, then SetIecOutEncodedType(3, 5), connect eARC, arc_bypass) for the leased renderer,
     * with no decoder info (x22) and output 5 (w23). */
    {EF_sndout_connect_output, 0x94, 0x910243e0, WHEN_HBR(), CONNECT_LEASED(23, 5, 0x90, 0x2c4)},
    /* _AUDIO_ConnectOutput_FindOutCtrlModule, ES-renderer branch, at `mov w28, w25`: the input rate
     * that becomes the eARC transmitter clock and format rate (LG's default 48000 without decoder
     * info). */
    {EF__AUDIO_ConnectOutput_FindOutCtrlModule, 0x22c, 0x2a1903fc, WHEN_HBR(), ES_RATE(25)},
    /* _AUDIO_ConnectOutput_FindOutModule, eARC port, at `ldp w6, w7, [sp, #0x44]` just before it
     * sends the ARC module its es-out (sp + 0x44), mode (+0x48) and channels (+0x4c). */
    {EF__AUDIO_ConnectOutput_FindOutModule, 0xc4, 0x29489fe6, WHEN_HBR(), ES_FORCE(0x44)},
    /* HDMI, EARC_HDMI_HOOK on; the word of sndout_earc_output_type above is theirs too when no
     * lease is held. decoder_hdmi_audiomode_get ("AudioMode", which LG's service polls) at `ldr
     * w1, [sp, #0x9c]`, after KDRV_HDMI21_HAL_Rx_GetAudioInfo(x22 = port, sp + 0x98). */
    {EF_decoder_hdmi_audiomode_get, 0x40, 0xb9409fe1, HDMI_INFO(22, 0x98, 1)},
    /* decoder_config at `ldr w2, [sp, #0x130]`, after the same call (x28 = port, sp + 0x128). */
    {EF_decoder_config, 0x638, 0xb94133e2, HDMI_INFO(28, 0x128, 0)},
    /* MIXED_IP_AUDIO_SetEarcOutputFormat(format, rate). */
    {EF_MIXED_IP_AUDIO_SetEarcOutputFormat, 0, 0xa9be7bfd, HDMI_FORMAT(0)},
    /* aud_log_default(core, time, text): LG's driver prints each line of the audio DSPs' own logs here. */
    {EF_aud_log_default, 0, 0xd10143ff, HDMI_LOG()},
    /* The receiver's interrupt and LG's 30 ms poll, each just after reading the format detectors. */
    {EF_HDMI21_HAL_Rx_Check_CSDIrq, 0x160, 0x12190019, HDMI_HOLD(1)},
    {EF_HDMI21_HAL_Rx_Get_AudioType, 0xa4, 0x397a9a62, HDMI_HOLD(0)},
    /* Optical, EARC_OPTICAL_HOOK on. _spdif_connect_output at `mov w24, w0`: w0 is the encoded type LG picked for
     * the optical output (0 PCM, 1 AC-3, 5 bypass), x21 the output type it was called with. */
    {EF__spdif_connect_output, 0x88, 0x2a0003f8, OPTICAL_CONNECT(21)},
    /* sndout_spdif_output_type at `str w19, [x0, #0x268]`: w19 and w20 are the types it was given for optical and
     * ARC (u64s, checked as u32s), w1 and w2 the ones it holds. It connects again when w19 and w1 differ. */
    {EF_sndout_spdif_output_type, 0x34, 0xb9026813, OPTICAL_AGAIN()},
    /* _AUDIO_SetDecoderParam_Input at `cmp w0, #1`, for an HDMI input only: w0 is the decoder's codec (1 PCM),
     * x19 the decoder. What follows picks how the DSP hands the input on (0x4301000c): 0 for PCM, 1 for AC-3. */
    {EF__AUDIO_SetDecoderParam_Input, 0x210, 0x7100041f, OPTICAL_PACK(19)},
};

/* LG's eARC-on byte and main renderer index: the one byte store in sndout_earc_onoff and the
 * one word load in AUDIO_GetMainAudioIndex, cross-checked against their kallsyms names. */
static volatile u8 *earc_on;
static volatile u32 *earc_main_index;
/* LG's eARC output mode/format (0 PCM, 1 ES), read by KDRV_AUDIO_UpdateArcSamplingFreq for the
 * transmitter format and rewritten by every _AUDIO_ConnectOutput_FindOutModule; es_out writes it. */
static volatile u32 *earc_arc_format;

static const char *earc_target_derive(const struct earc_code *fns)
{
    struct earc_scan scan;
    earc_scan(&fns[EF_sndout_earc_onoff], 1, 1, &scan);
    if (scan.found != 1 || scan.address != kallsyms_lookup_name("_gSndOutEarcOnOff"))
        return "_gSndOutEarcOnOff";
    earc_on = (volatile u8 *)scan.address;
    earc_scan(&fns[EF_AUDIO_GetMainAudioIndex], 4, 0, &scan);
    if (scan.found != 1 || scan.address != kallsyms_lookup_name("_gMainAudioIndex"))
        return "_gMainAudioIndex";
    earc_main_index = (volatile u32 *)scan.address;
    return 0;
}

/* The word _AUDIO_ConnectOutput_FindOutModule clears at +0x70 (`adrp`, `str wzr`). */
static const char *earc_target_derive_hbr(const struct earc_code *fns)
{
    const struct earc_code *fn = &fns[EF__AUDIO_ConnectOutput_FindOutModule];
    struct earc_code clear = {fn->address + 0x70, fn->words + 0x70 / 4, 2};
    struct earc_scan scan;
    earc_scan(&clear, 4, 1, &scan);
    if (scan.found != 1 || scan.address != kallsyms_lookup_name("gArcOutModeFormat"))
        return "gArcOutModeFormat";
    earc_arc_format = (volatile u32 *)scan.address;
    return 0;
}

/* LG's decoder_info[2], 0x68 bytes each. At +0 is the handle of the open decoder (`ldr x3, [x3, x1]`),
 * which decoder_stop clears; decoder_connect stores the connected input at +20 (`str
 * w20, [x21, #20]`) and decoder_disconnect clears it. The array is decoder_connect's `adrp` at +0x28
 * and the two `add`s at +0x2c and +0x38; the shape pins their places and the size of an entry. */
static const volatile u8 *earc_decoder_info;

static const char *earc_target_derive_hdmi(const struct earc_code *fns)
{
    const struct earc_code *fn = &fns[EF_decoder_connect];
    u32 page = fn->words[0x28 / 4];
    s64 pages = (s64)((u64)((page >> 5) & 0x7ffff) << 45 | (u64)((page >> 29) & 3) << 43) >> 43;
    u64 address = ((fn->address + 0x28) & ~0xfffUL) + (u64)(pages << 12)
        + ((fn->words[0x2c / 4] >> 10) & 0xfff) + ((fn->words[0x38 / 4] >> 10) & 0xfff);
    if (address != kallsyms_lookup_name("decoder_info") || fn->words[0x58 / 4] != 0xb90016b4
        || fn->words[0x6c / 4] != 0xf8616863)
        return "decoder_info";
    earc_decoder_info = (const volatile u8 *)address;
    return 0;
}

/* LG's records of its outputs, all from _spdif_connect_output: gAlsaSndoutOutputInfo (+0x8c; the type set for
 * optical is at +0x268, which sndout_spdif_output_type's shape pins), _gMasterInfo (+0xa4; its mixer's device is at
 * +0x1f0, and _ConnectOutputIndex's shape pins the device of each output, 56 bytes apart from +0x38), and the
 * list of connected outputs (+0x2b4; an entry's output is at +0x10). */
static const volatile u32 *earc_optical_type;
static const volatile u64 *earc_optical_device, *earc_mixer_device;
static const u64 *earc_connected;

static u64 earc_page_add(const struct earc_code *fn, u32 at)
{
    u32 page = fn->words[at / 4], add = fn->words[at / 4 + 1];
    s64 pages = (s64)((u64)((page >> 5) & 0x7ffff) << 45 | (u64)((page >> 29) & 3) << 43) >> 43;
    return ((fn->address + at) & ~0xfffUL) + (u64)(pages << 12) + ((add >> 10) & 0xfff);
}

static const char *earc_target_derive_optical(const struct earc_code *fns)
{
    const struct earc_code *fn = &fns[EF__spdif_connect_output];
    u64 outputs = earc_page_add(fn, 0x8c), master = earc_page_add(fn, 0xa4), log = earc_page_add(fn, 0x2b4);
    if (outputs != kallsyms_lookup_name("gAlsaSndoutOutputInfo")
        || outputs != earc_page_add(&fns[EF_sndout_spdif_output_type], 0x24)
        || outputs + 0x268 != kallsyms_lookup_name("gAlsaSndoutSpdifOutputType"))
        return "gAlsaSndoutOutputInfo";
    if (master != kallsyms_lookup_name("_gMasterInfo") || master != earc_page_add(&fns[EF__ConnectOutputIndex], 0x34))
        return "_gMasterInfo";
    if (log + 0x38 != kallsyms_lookup_name("alsa_sndout_connect_list"))
        return "alsa_sndout_connect_list";
    earc_optical_type = (const volatile u32 *)(outputs + 0x268);
    earc_optical_device = (const volatile u64 *)(master + 0x38 + 2 * 56);
    earc_mixer_device = (const volatile u64 *)(master + 0x1f0);
    earc_connected = (const u64 *)(log + 0x38);
    return 0;
}

#endif
