// node make-image.cjs CAPTURE WORK: a bootable copy of CAPTURE/kernel.bin whose BASE_Init
// branches to the harness (placed over the GFX driver and the start of the GPIO driver, unused
// by then), with the hardware leaves and the functions the HBR hooks feed stubbed. Every address
// comes from CAPTURE/kallsyms.txt; the module's functions stay intact.
const fs = require('node:fs');
const assert = require('node:assert/strict');

const [capture, work] = process.argv.slice(2);
const original = fs.readFileSync(capture + '/kernel.bin');
const copy = Buffer.from(original);
const symbols = fs.readFileSync(capture + '/kallsyms.txt', 'utf8').trim().split('\n')
    .map(line => line.trim().split(/\s+/)).filter(f => f.length === 3)
    .map(([address, , name]) => ({address: BigInt('0x' + address), name}))
    .sort((a, b) => (a.address < b.address ? -1 : a.address > b.address ? 1 : 0));
const named = new Map();
for (const s of symbols) named.set(s.name, named.has(s.name) ? null : s.address);
const at = name => { assert.ok(named.get(name), name); return named.get(name); };
const end = name => symbols.find(s => s.address > at(name)).address;
const base = at('_text');
const offset = address => Number(address - base);

const harness = new Map(fs.readFileSync(work + '/harness-symbols.txt', 'utf8').trim().split('\n')
    .map(line => line.trim().split(/\s+/)).map(([address, , name]) => [name, BigInt('0x' + address)]));
const entry = at('BASE_Init'), target = harness.get('harness_entry');
assert.ok(target >= at('GFX_InitCfg') && target < at('GFX_InitCfg') + 64n, 'harness not linked at GFX_InitCfg');
const code = fs.readFileSync(work + '/harness.bin');
const covered = symbols.filter(s => s.address >= target && s.address < harness.get('harness_bss_end'));
// isExistFile sits inside the GPIO driver; its one caller is print_gpio_status_proc_fops.
// On webOS 6 the HDMI driver's file layer and its HDMI 2.0 controller follow; the tests replace the HAL call
// under the one, and nothing on these TVs' HDMI 2.1 uses the other.
const unused = s => /gfx|gpio/i.test(s.name) || s.name === 'isExistFile'
    || (harness.get('harness_audio_info') && /^_*HDMI20_|^HDMI21_(HDCP23_)?Module_|^(open|print)__?(g|lgtv)_hdmi20_|^hdmi_rx_(ctrl|scdc|refresh_audio_clk|clear_isr_counter)|^(shift_and_mask|isr_type_to_str)$|^io_(read|write)$|^(first_bit_set|interrupts_cfg|control_clk_range)\./.test(s.name));
assert.ok(covered.every(unused), 'harness overwrites other code: ' + covered.filter(s => !unused(s)).map(s => s.name));
assert.equal(original.readUInt32LE(offset(entry)), 0xa9b87bfd, 'BASE_Init does not start with stp x29, x30, [sp, #-128]!');
copy.writeUInt32LE((0x14000000 | (Number((target - entry) / 4n) & 0x3ffffff)) >>> 0, offset(entry));
code.copy(copy, offset(target));
const stubs = [['AUDIO_IMC_SendCmdParam', 'harness_imc'], ['AUDIO_IMC_SendCmd', 'harness_noop'],
    ['LOGM_WriteLog', 'harness_noop'], ['AUDIO_RM_GetDeviceIndex', 'harness_lookup'],
    ['AUDIO_ConnectOutputIndex', 'harness_connect'], ['decoder_config_output', 'harness_decoder'],
    ['MIXED_IP_AUDIO_SetEarcChannel', 'harness_channels'], ['KDRV_AUDIO_UpdateArcSamplingFreq', 'harness_rate'],
    ['KDRV_AUDIO_GetRendererInfoIndex', 'harness_renderer'], ['MIXED_IP_AUDIO_SetOutputClockSource', 'harness_noop'],
    ['MIXED_IP_AUDIO_SetArcFreq', 'harness_noop']];
if (harness.get('harness_decoder_info')) {
    // The CX module hooks AUDIO_ConnectOutputIndex itself, so that one runs up to its parameter check.
    stubs.find(([name]) => name === 'AUDIO_ConnectOutputIndex').splice(0, 2, '_AUDIO_ConnectOutput_CheckParams', 'harness_connect_params');
    stubs.push(['KDRV_AUDIO_GetDecoderInfoIndex', 'harness_decoder_info'],
        ['_AUDIO_DisconnectOutput_CheckParams', 'harness_disconnect'], ['AUDIO_RM_GetDevInfo', 'harness_device_info']);
}
if (harness.get('harness_audio_info')) stubs.push(['KDRV_HDMI21_HAL_Rx_GetAudioInfo', 'harness_audio_info'],
    ['KDRV_AUDIO_GetDecoderInfoIndex', 'harness_main_decoder']);
for (const [name, replacement] of stubs) {
    assert.ok(harness.get(replacement), replacement);
    copy.writeUInt32LE(0x58000050, offset(at(name)));
    copy.writeUInt32LE(0xd61f0200, offset(at(name)) + 4);
    copy.writeBigUInt64LE(harness.get(replacement), offset(at(name)) + 8);
}
fs.writeFileSync(work + '/kernel-real.bin', copy);
console.log(`emulation image: ${code.length} harness bytes at GFX_InitCfg, ${stubs.length} stubs`);
