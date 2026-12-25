# Third-party software

The code in this repository is under the [MIT license](LICENSE). This page lists
the work of other people that is in it, or that ends up in the program you build.

No data file of the original game is in this repository. The screenshots in
`docs/images/` show the game's art, and so do the icon and the start page of the ready VPK.

## In this repository

| What | Where | License |
|---|---|---|
| [OpenRecet](https://github.com/Francesco149/openrecet), the engine (started from commit `900bfee11a04`) | `src/`, `tests/` | MIT, see [LICENSE](LICENSE) |

The arrays in `src/vita/*_gxp.h` are small GPU programs written for this port. They
are stored in compiled form, because Sony's shader compiler runs only on the
console and cannot be shipped here.

## Downloaded for the build

| What | Used for | License |
|---|---|---|
| [sse2neon](https://github.com/DLTcollab/sse2neon) v1.9.1 | the engine's SSE2 math on ARM (one header file) | MIT |
| [VitaSDK](https://vitasdk.org) | compiler, C library and Vita headers | MIT, BSD and others; GCC is GPL, and its runtime library has the GCC Runtime Library Exception |

## Libraries linked into the program

They come with VitaSDK or with its package tool `vdpm`. The linker takes only the
parts that are used.

| Library | Used for | License |
|---|---|---|
| [libvita2d](https://github.com/xerpi/libvita2d) | screen, textures, 2D drawing | MIT |
| [SDL2](https://www.libsdl.org) | sound output | zlib license |
| [libjpeg-turbo](https://libjpeg-turbo.org) | pictures of the opening movie | IJG license and modified BSD license |
| [libspng](https://libspng.org) | comes inside libjpeg-turbo | BSD 2-Clause |
| [zlib](https://zlib.net) | comes with libspng | zlib license |
| [FreeType](https://freetype.org) | on the link line for libvita2d; the port draws no text with it, so nothing of it is in the program now | FreeType License (FTL) |
| [libpng](http://www.libpng.org/pub/png/libpng.html) | the same | libpng license |

This software is based in part on the work of the Independent JPEG Group.

The license texts of these libraries are in
[`src/vita/LICENSES.txt`](src/vita/LICENSES.txt), and every built VPK contains that file. A build made
with `build.sh` also has data of your own game copy next to it; that part must not
be given away.

## Tools

`tools/` uses Python and its standard library. FFmpeg, if installed, converts
the opening movie; it is not part of the program.
