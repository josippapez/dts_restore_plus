Dolby Vision RPU samples (metadata only, no picture or sound) from https://github.com/quietvoid/dovi_tool
(MIT, see LICENSE.dovi_tool), commit 614c816b6446dcd1dbaf433403d499a6026fbb5a: a profile 7 FEL and a profile 7 MEL RPU.

Additional single-RPU metadata-only samples from quietvoid/dovi_tool,
commit 41dae646193c12de152333ff5dbc33579cb9ef4a, assets/tests:
profile5.bin -> p5_orig.bin, profile8.bin -> p8_orig.bin,
cmv40_full_rpu.bin -> cmv40_orig.bin. Same MIT license.

Automatic CMv4.0 append (v1.2.4 trial):
- Off: no append, ordinary profile conversion unchanged.
- Always: same append behavior as v1.2.3; L2 remains in the RPU but the TV
  may ignore it in CMv4 mode.
- Auto (no L2): inspect the first encountered base-layer RPU, only append
  if it has display management data and neither Level 2 nor native CMv4.
  Any subsequent L2/native CMv4 or invalid RPU permanently disables the
  append for this playback. No L2-to-L8 conversion.
- The sticky decision belongs to the playback, not individual HLS segments
  or an audio converter handle. A new playback resets it. In a resumed
  stream the first encountered RPU may not be the first RPU in the file.
- This is not a full-file pre-scan; a late L2 may follow earlier appended
  frames. The TV's behavior across that one-way transition is unverified.
- Stats for Nerds distinguishes auto bypass (L2), native CMv4, and
  successful append. Counts describe completed converter output, not
  proof of the television's display mode.
- Tested host-side: Rust RPU serialization and P7->8.1, C packet routing
  and sticky policy across simulated converter restart, diagnostic output.
