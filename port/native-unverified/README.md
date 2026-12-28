# Native SPU routines not yet verified (not compiled)

port/CMakeLists.txt compiles only port/native/*.c. The files here were written
as first drafts and are kept out of the build until each one has been checked
against its lifted function:

- `spu_skin_8b2b.c`: skinning job, 1-bone (func_00000380), 2-bone
  (func_00001430) and 3-bone (func_000029A0). Normalises with `1.0f / sqrtf`
  instead of the SPU's frsqest + Newton steps, so it is not bit-exact. It also
  calls `spu_mpyui`, which is not declared, so it does not compile. The 1-bone
  case is covered by the exact routine in port/native/native_skin_8b2b.c.

The FMOD powf4 and mono-to-8 mixer drafts were replaced by exact routines
(port/native/native_powf4_0001.c, native_mix8_3a50.c).

To bring one in: make it exact (or measure its error and accept it on
purpose), pass `AFRO_SPU_NATIVE=check` on the tablet with 0 differences, then
move it to port/native/.
