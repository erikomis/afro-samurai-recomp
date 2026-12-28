# Native SPU routines not yet verified (not compiled)

port/CMakeLists.txt compiles only port/native/*.c. All earlier drafts have been
replaced by bit-exact native routines in port/native/:

- `native_skin_8b2b.c`, `native_skin2_8b2b.c`, `native_skin3_8b2b.c`, and
  `native_skin4_8b2b.c` (1-, 2-, 3-, and 4-bone skinning in
  `job_8B2B4776E3A079D8`)
- `native_reverb_0017.c` (FMOD reverb plugin)
- `native_biquad_0011.c` (FMOD 4th-order cascaded biquad DSP plugin)
- `native_powf4_0001.c`, `native_mix8_3a50.c`, `native_mix8_38e0.c`,
  `native_synth_0001.c`, `native_dct64_0001.c`, `native_resamp_0001.c`, and
  `native_getbits_0001.c` (FMOD SPU mixer: powf4, mono-to-8ch, 8ch-to-8ch,
  MP3 polyphase synthesis, MP3 32->64 DCT-II, linear resampler, and MP3
  bitstream getbits)

Keep new unverified drafts here until they are bit-exact (or have measured,
accepted error) and pass `AFRO_SPU_NATIVE=check` on the tablet with 0
differences, then move them to port/native/.
