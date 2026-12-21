# lsfg-convert

Turns a user's own Lossless Scaling library (`Lossless.dll` or `lsfg-vk.dll`) into a graph pack: a file with the frame
generator's passes and its shaders in PS5 machine code. No Windows is needed. The library's shaders and everything made
from them belong to Lossless Scaling: do not share them. This repository holds none of them.

    tools/fetch-compiler.sh
    make
    build/lsfg-convert <your .dll> 3840 2160 lsfg4.ngp --model 4 --flow 50

Models: `3.1`, `3.1-fast`, `4`, `4-fast`. `--fp16` uses the half precision shaders. `4` needs `lsfg-vk.dll`.
`lsfg_convert.h` is the same as a library. `make build/lsfg-convert-ps5.elf` builds it for the console with
`PS5_PAYLOAD_SDK`; `tools/build-android.sh <NDK>` builds it for Android.

`make build/lsfg-convert.elf` builds the helper that [PS5-Tools](https://github.com/maxjivi05/PS5-Tools) starts on the
console (`src/console_helper.c`). It reads one order from `/data/ps5-tools/lossless`, writes the pack and its result there
and exits. PS5-Tools accepts only the exact file it knows by SHA-256. `build/lsfg-convert-helper` is the same for a PC.

`tests/run.sh <your .dll> <private folder>` checks packs and plays them on this PC with Vulkan. `tests/equiv.cpp`
compares every rewritten shader with its original, `tests/compare_graphs.py` the LSFG 4 graph with FGNG's, and
`tests/refchain.cpp` (`DROIDDECK_LSFG=<folder>`) plays the LSFG 3.1 chain of DroidDeck.

## Credits and licence

GPL-3.0-or-later.

- [FGNG](https://github.com/Swordpdf/ps5-fgng), GPL-3.0-or-later: the graph pack format, its checker, and `ngsc.c` and
  `ngpack.py`, which `src/compile.cpp` ports.
- [ps5-opengl](https://github.com/darkxex/ps5-opengl), GPL-3.0-or-later: the PS5 patch and build files of the compiler.
- opengnm-psbc, MIT, with Mesa's NIR and ACO, MIT: the shader compiler.
- DroidDeck's LSFG 3.1 chain, GPL-3.0, from Eden and the GPL releases of lsfg-vk: the LSFG 3.1 pass order, and the
  reference of the tests.
- [LSFG4-VK](https://github.com/AreChen/LSFG4-VK), GPL-3.0-only: how the LSFG 4 colour pyramid behaves. No code is taken.
- Vulkan-Headers, Apache-2.0 or MIT; glslang and SPIRV-Tools as build tools.
