# tools

- `crcmod.py` — pure-Python `crcmod.mkCrcFun` shim. Drop it next to
  `jl-misctools/firmware/fwunpack_newfw.py`. Needed because the real `crcmod`
  package fails to build a C wheel on bare ARM (Apple-Silicon Mac / ARM Ubuntu
  VM) with no suitable toolchain. Verified against the CRC-16-CCITT check
  vector (`0x31C3`).
- `unpack.sh` — one-shot: clones jl-misctools, drops in the shim, runs the
  unpacker. `./tools/unpack.sh /path/to/tiivoo.ufw [outdir]`.
