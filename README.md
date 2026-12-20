# greywin
This filter turns 16-bit grey pictures into RGB for display, with the rescale
and window their source declares (DICOM Modality and VOI LUTs), or the range
of the picture.

## What it does

The input is 16-bit grey, little endian, the stored value right-aligned
(`GF_4CC('G','R','1','6')`, a format GPAC does not have, shared by value with
the `dicom` filter and the decoders it feeds). For each pixel:

1. the `BitsStored` low bits are kept, and their sign extended when
   `PixelSigned` is set - high bits that carry overlays are dropped;
2. the modality value is `stored * RescaleSlope + RescaleIntercept`
   (DICOM PS3.3 C.11.1);
3. the window `WindowCenter` / `WindowWidth` brings it to 0..255 with the
   `VOILUTFunction` - LINEAR (the default), LINEAR_EXACT or SIGMOID
   (PS3.3 C.11.2.1.2 and C.11.2.1.3);
4. `GreyInverted` (MONOCHROME1) swaps black and white;
5. the value is replicated on R, G and B.

Without a window, the picture's own range is shown: centre
`(min + max + 1) / 2`, width `max - min + 1`, in modality values, as DCMTK's
`+Wm` does. The `wc` and `ww` options, when given, replace the window of the
source.

LINEAR is computed as a slope from the window's left border, and the result
truncated, as DCMTK does: the standard defines the function, not the
rounding to 8 bits, and the two then give the same pixels. On the DICOM test
files the output is identical to DCMTK's `dcm2img` pixel for pixel.

The filter declares its pixel formats as convertible, so the session loads it
by itself between a source of 16-bit grey and a sink that wants RGB.

## Requirements

[CMake](https://cmake.org/) is used as a build system. To install it, follow
[Debian build instructions](developing_in_debian.md).

[Emscripten SDK](https://emscripten.org/) is required for building
WebAssembly artifacts. To install it, follow the
[Download and Install](https://emscripten.org/docs/getting_started/downloads.html)
guide:

```bash
cd $OPT

# Get the emsdk repo.
git clone https://github.com/emscripten-core/emsdk.git

# Enter that directory.
cd emsdk

# Download and install the latest SDK tools.
./emsdk install latest

# Make the "latest" SDK "active" for the current user. (writes ~/.emscripten file)
./emsdk activate latest
```

## Building the accessor

```bash
# Setup EMSDK and other environment variables. In practice EMSDK is set to be
# $OPT/emsdk.
source $OPT/emsdk/emsdk_env.sh

# Assuming you are in the root level of the cloned repo :
emcmake cmake .
emmake make
```

Once built, you can use and distribute greywin_1.wasm with your universal tags.

## Documentation

For more details, please visit our documentation at https://bevara.com/documentation/develop/.
