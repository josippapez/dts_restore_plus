/* SPDX-License-Identifier: GPL-2.0-only */
/* target/legacy-audio for the CX (kernel 4.4.84-219, webOS 5, firmware 04.64.00): the same LG
 * driver and the same hooks as the C1, at the CX's offsets and registers. No address is built
 * in: each function comes from kallsyms and must have the analysed shape (core/code.h). */
#ifndef EARC_TARGET_LEGACY_AUDIO_CX_H
#define EARC_TARGET_LEGACY_AUDIO_CX_H

/* X(name, instructions, shape, alt). The kernel's own break-hook and patching code is the C1's. */
#define EARC_FUNCTIONS(X) \
    X(brk_handler, 48, 0xf9b3ebae, 0) \
    X(register_break_hook, 22, 0x1b85b958, 0) \
    X(unregister_break_hook, 22, 0xa9f2f344, 0) \
    X(aarch64_insn_patch_text, 48, 0x5b32365f, 0) \
    X(__aarch64_insn_write, 68, 0x2b0c4fa9, 0) \
    X(AUDIO_SetIecOutEncodedType, 72, 0x29187992, 0) \
    X(sndout_earc_output_type, 98, 0x434f04d7, 0) \
    X(_AUDIO_SetSRCFormat, 62, 0x26dc9dea, 0) \
    X(sndout_earc_onoff, 62, 0x3f89201a, 0) \
    X(AUDIO_GetMainAudioIndex, 22, 0xc02d33eb, 0) \
    X(sndout_connect_output, 336, 0x8d00f84a, 0) \
    X(_arc_connect_output, 196, 0xd8dfd941, 0) \
    X(_AUDIO_ConnectRenderer, 190, 0x694ba600, 0) \
    X(_AUDIO_ConnectOutput_FindOutCtrlModule, 282, 0xfd824125, 0) \
    X(_AUDIO_ConnectOutput_FindConnectModule, 396, 0x374c07d2, 0) \
    X(_AUDIO_ConnectOutput_FindOutModule, 270, 0xfa09f07c, 0) \
    X(AUDIO_DisconnectOutputIndex, 252, 0xbede4c33, 0) \
    X(AUDIO_ConnectOutputIndex, 306, 0xb8ab472d, 0)
#include "../../core/code.h"

enum { EARC_HBR_FUNCTION = EF__AUDIO_ConnectOutput_FindOutModule, EARC_HBR_HOOK = 3 };
/* LG's handler of the eARC word, which core.h calls at the lease's end (EARC_HOLD_WORD). */
#define EARC_TARGET_HOLD_WORD EF_sndout_earc_output_type
/* The lease option q (core.h): one eARC start per play. Needs EARC_TARGET_HOLD_WORD. */
#define EARC_TARGET_QUIET

/* Encoded types as on the C1: 3 = ARC port, 6 = MAT (the CX accepts 0 to 6). Pinned offsets:
 * renderer + 0x1a8 = device (the C1's 0x1b0) and device + 0x8c = index (_AUDIO_ConnectRenderer),
 * request + 0x68 = mix flag, _AUDIO_SetSRCFormat's format at sp + 0x40. */
static const struct earc_hook earc_hooks[] = {
    {EF_AUDIO_SetIecOutEncodedType, 0, 0xa9bd7bfd, WHEN_EARC_PORT(0, 3), SET_REG(1, 6)},
    /* audiooutputd (libumi) writes the word again at every audio or video info message of the
     * player and every eARC status of the receiver, and for a DTS track it is PCM (2,1,0,0,mix):
     * a changed word reconnects eARC, and liblxa connects no ES renderer while it is PCM. The
     * leased stream keeps 2,5,0,0,0; LG's handler takes the PCM word when the lease ends. */
    {EF_sndout_earc_output_type, 0, 0xd10203ff, WHEN_LEASE(), HOLD_WORD(1, 0x48)},
    /* x20 = renderer here. */
    {EF__AUDIO_SetSRCFormat, 0x64, 0x52800400, WHEN_LEASE_DEVICE(20, 0x1a8, 0x8c), CARRIER(0x40)},
    /* HBR. At `add x0, sp, #0xa0`, before it asks for the main audio, into LG's bypass branch at
     * +0x374, which sets its own format base (x22), looks up the ES renderer (main index at
     * sp + 0xa0, 7, 2) and passes encoded type 5 itself. x21 is the decoder info here: 0. */
    {EF_sndout_connect_output, 0xa0, 0x910283e0, WHEN_HBR(), CONNECT_LEASED(21, 0, 0xa0, 0x374)},
    /* ES-renderer branch with decoder info, at `mov w27, w25`. Without decoder info the CX logs
     * "GetDecoderInfo error" and connects nothing; the DD+ carrier always has a decoder. */
    {EF__AUDIO_ConnectOutput_FindOutCtrlModule, 0x27c, 0x2a1903fb, WHEN_HBR(), ES_RATE(25)},
    /* eARC port, at `ldp w6, w7, [sp, #0x54]`: es-out (sp + 0x54), mode, channels (sp + 0x5c). */
    {EF__AUDIO_ConnectOutput_FindOutModule, 0xb8, 0x294a9fe6, WHEN_HBR(), ES_FORCE(0x54)},
    /* The same branch at `ldr w2, [sp, #0xa0]`, with the encoded type and the gain set and nothing
     * connected yet, to the instruction after its connects (an ES renderer's or the main audio's).
     * Without the hook at +0xa0 LG's function connects nothing for a player's track either: its
     * decoder input is 10 (+0xb8), and liblxa connects the ES renderer itself. */
    {EF_sndout_connect_output, 0x3a4, 0xb940a3e2, WHEN_QUIET(), SKIP(0x3cc)},
    /* Every connect ends up here, at its first instruction; +0xa0 is its ret. After a track switch
     * the sink disconnects the last track's ES renderer through liblxa, and once eARC is empty LG's
     * AUD_MASTER_IOW_DISCONNECT_OUTPUT ioctl connects the main audio ("Connect PCM(auto)"). Under the
     * lease that is a MAT start right before this track's ES renderer, and the Denon stays on it. */
    {EF_AUDIO_ConnectOutputIndex, 0, 0xd10283ff, WHEN_HBR(), MAIN_CONNECT(0x290, 0xa0)},
};

static volatile u8 *earc_on;
static volatile u32 *earc_main_index;
static volatile u32 *earc_arc_format;
static volatile u64 *earc_port_device;  /* what eARC is connected to, 0 for nothing */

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

/* The word _AUDIO_ConnectOutput_FindOutModule clears at +0x6c (`adrp`, `mov w6, #0`, `str wzr`). */
static const char *earc_target_derive_hbr(const struct earc_code *fns)
{
    const struct earc_code *fn = &fns[EF__AUDIO_ConnectOutput_FindOutModule];
    struct earc_code clear = {fn->address + 0x6c, fn->words + 0x6c / 4, 3};
    struct earc_scan scan;
    u32 master[3];
    earc_scan(&clear, 4, 1, &scan);
    if (scan.found != 1 || scan.address != kallsyms_lookup_name("gArcOutModeFormat"))
        return "gArcOutModeFormat";
    earc_arc_format = (volatile u32 *)scan.address;
    /* _gMasterInfo keeps its outputs' devices at +0x40, 64 bytes apart, and eARC is output 3
     * (AUDIO_DisconnectOutputIndex +0x104 to +0x13c). x19 is its address (`adrp`, `add` at +0x10)
     * and +0x74 reads its word at +0x10; an epilogue in between hides that from one scan. */
    fn = &fns[EF_AUDIO_DisconnectOutputIndex];
    master[0] = fn->words[0x10 / 4];
    master[1] = fn->words[0x14 / 4];
    master[2] = fn->words[0x74 / 4];
    clear.address = fn->address + 0x10;
    clear.words = master;
    earc_scan(&clear, 4, 0, &scan);
    if (scan.found != 1 || scan.address != kallsyms_lookup_name("_gMasterInfo") + 0x10)
        return "_gMasterInfo";
    earc_port_device = (volatile u64 *)(scan.address - 0x10 + 0x40 + 3 * 64);
    return 0;
}

#endif
