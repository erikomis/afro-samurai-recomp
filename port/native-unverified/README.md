# Native SPU routines not yet verified (not compiled)

port/CMakeLists.txt compiles only port/native/*.c. The files here were written
as first drafts and are kept out of the build until each one has been checked
against its lifted function:

- `spu_skin_8b2b.c`: skinning job, 1-bone (func_00000380), 2-bone
  (func_00001430) and 3-bone (func_000029A0). Normalises with `1.0f / sqrtf`
  instead of the SPU's frsqest + Newton steps, so it is not bit-exact. It also
  calls `spu_mpyui`, which is not declared, so it does not compile. The 1-bone
  case is covered by the exact routine in port/native/native_skin_8b2b.c.
- `spu_powf4_0001.c`: FMOD mixer powf4 (spu_0001 func_0000F088). Uses libm
  `log2f`/`exp2f` instead of the SPU polynomial, so it is not bit-exact. It
  reads `u128::_f`, which does not exist, so it does not compile.
- `spu_mix8_3a50.c`: FMOD mono to 8-channel mixer (spu_0001 func_00003A50).
  It compiles. It uses a fused multiply-add, and that has not been compared
  with the lifted code's rounding. It does not mask LS addresses to 18 bits.

To bring one in: make it exact (or measure its error and accept it on
purpose), pass `AFRO_SPU_NATIVE=check` on the tablet with 0 differences, then
move it to port/native/.
