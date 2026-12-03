<!-- SPDX-License-Identifier: GPL-3.0-or-later -->

# llimage: what the cleanup found

Cleanup pass, part 1 (bugs and safety), branch `clean/llimage` on release-clean 44a634e2a8f, 2026-12-03. Sources: a
read of every file of `indra/llimage`, the analysis runs on the branch (47064288779 and later), and the codec probe
runs on `clean/llimagej2coj` and `clean/llimagej2cneo`. Every case is Linden Lab code unless it says otherwise.

As the owner decided on 2026-12-03, these fixes stay on release-clean: they are not hotfixed onto the shipping lines,
and the clean code is tested in world once, when the whole pass is done.

## Memory safety and crashes

| Where | What went wrong | Fix |
|---|---|---|
| `llpngwrapper.cpp` `readPng` | libpng accepts widths and heights up to 1,000,000. The wrapper cut them to 16 bits for the `LLImageRaw` and then read every row at full width into it: a PNG 70,000 pixels wide wrote about 200 KB past the buffer. Any PNG the viewer opens can do it: a local texture, an upload, a texture URL ending in `.png`. | libpng's user limits set to 65,535, so the header is refused. Test with a 70,000-wide and a 70,000-tall header. |
| `llimagejpeg.cpp` | libjpeg's errors jumped back through one `static jmp_buf` shared by every instance, while JPEGs decode on the decode pool's threads: one thread's error could `longjmp` onto another thread's stack. On ARM64 the jump was skipped altogether ("setjmp will crash"), most likely because the error handler destroyed the decompressor and the jump target destroyed it again. | One error manager with its own `jmp_buf` per call (libjpeg's documented pattern) and one destroy per path, on every platform. No ARM64 build is in CI. |
| `llimagejpeg.cpp` `skip_input_data` | A marker whose length ran past the end wrapped `bytes_in_buffer` and read past the file. | The skip stops at the end, and the next read finds the end of the file. Test with a comment marker, whose body libjpeg skips straight through this function. |
| `llimagetga.cpp` run-length decoders | No bound on the output: a packet longer than the pixels left wrote past the image. The input bound was off by the header size. | One bounded expander for all seven run-length loops. Tests for overrun and cut-short data. |
| `llimagetga.cpp` `updateData` | ID field copied into a 256-byte buffer and color map copied without checking either lay inside the file. | Both checked; color map in a `std::vector`. |
| `llimagebmp.cpp` `updateData`, `decode` | Header fields, masks, palette and pixel rows read without checking the file length; the bitmap offset could make a negative size; the V4 palette offset used the wrong struct size (52 instead of 68). | Every field and row bounds-checked in 64 bits; byte reads instead of unaligned loads. Tests. The 16-bit path, unreachable (16-bit files were refused) and with a loop that never ended on an empty mask, is removed. |
| `llimagedxt.cpp` | Reachable from a `.dxt` or `.mip` texture URL or cache file. A short file was read past its end, and a short file, an unknown format or any compressed format stopped the viewer with `LL_ERRS`. `decode` copied the 4-byte-rounded mip size into an image without that padding: up to 3 bytes of heap overflow. | Size-checked header read by copy; only the uncompressed formats `decode` handles are accepted; exact copies. Tests. |
| `llimagedimensionsinfo.cpp` JPEG | The libjpeg error handler returned into libjpeg, which requires it never to return. | Per-call `longjmp`; dimensions from the header, without starting the decompressor. |
| `llimagedimensionsinfo.cpp` TGA | Length check covered 14 bytes of a 16-byte read; the two bytes of each dimension were read in an unspecified order. | Both fixed. |
| `llimagefilter.cpp` linearize | On a mostly black snapshot (shipped filters such as Autocontrast use it), the search walked below index 0 and read before the histogram on the stack. | Both searches bounded; an image with no range to stretch is left as it is (image change 4). Test. |
| `llimagefilter.cpp` convolve and stencils | An image 1 pixel wide or tall was written past its end; zero-width vignettes, zero-length gradients and zero-sum kernels divided by zero, and the NaN was cast to `U8` (undefined). | Guards; filters need an RGB or RGBA image. Test for the thin images. |
| `llimage.cpp` `appendData` | A failed reallocation overflowed the heap. | Checked; the data is freed with a warning. |
| `llimage.cpp` `save`, `copyData`, `optimizeAwayAlpha`, `copyScaled*` | Unchecked allocations; `save` called a partial write a success. | Checked. |

## Races

| Where | What went wrong | Fix |
|---|---|---|
| `llcommon/llerror.h` `CallSite::shouldLog` | Two plain bools read and written by several threads, the "cached" flag set before the answer: a reader could take an answer not written yet. Found during this pass. | One atomic byte (unknown, no, yes). |
| `llcommon/llerror.cpp` level setters | `setDefaultLevel`, `setFunctionLevel` and the other setters, `configure`, `resetSettingsConfig` and `restore` changed the level maps and the list of call sites without the log mutex that `shouldLog` reads them under, and cleared the caches before the change, so a logger could cache the old level in between. | The setters take the mutex (recursive) and clear the caches after the change. |
| `llimage.cpp` `sGlobalFormattedMemory` | The bytes held by formatted images (the `FORMATTED_MEM` statistic) were a plain integer changed on the decode threads, and a reallocation of the same size was counted twice, so it drifted up. | An atomic; each image keeps its own share and brings it to its data size after every change. |
| `llimagej2c.cpp` compression tester | Created and read by every `LLImageJ2C` on any thread with no synchronisation. | Made once under a mutex and published as an atomic; its statistics under their own mutex. |
| `llimage.cpp` image counters | `sRawImageCount` and `sAllocationErrors` were plain integers changed on the decode threads; one constructor did not count its image, so the count drifted down. | Atomics; every constructor counts. |
| `llimageworker.cpp` | The pool was destroyed, and its threads joined, after `mInFlight`, which running tasks still used. | The destructor joins first. |

## Wrong results

| Where | What | Fix |
|---|---|---|
| `llimagejpeg.cpp` `decode` | Returned true on every failure, so the decode pool and local textures took a refused file as decoded, with an uninitialised buffer. | Returns false on a hard error. Corrupt-data warnings still keep the image libjpeg recovered, and a file that runs out gets an end-of-image marker, as libjpeg's own sources do: a file cut inside its compressed data still decodes, as before; one cut inside its header is refused. Test. |
| `llimagefilter.cpp` histogram | A filter object kept the first image's histogram for its whole life, so a second image was filtered with the first one's. | Computed again for each image. |
| `llimage.cpp` `loadFromMemory` | Copied into the buffer without checking that it was allocated. | Checked, as are a null or empty buffer and a size past `S32`. |
| `llimagej2c.cpp` `calcDiscardLevelBytes` | Multiplied by the percentage in 32 bits and could overflow. | 64 bits. |
| `llimagepng.cpp` `encode` | The buffer did not count row filter bytes or deflate's overhead, so a tall narrow image failed to encode; a failed final allocation returned a stale buffer. | Sized for incompressible data; checked. |
| `llimagetga.cpp` `encode` | The image descriptor's bits were written one place low. | Fixed (no effect today: they are zeros). |

## Image changes (the owner checks these)

Each is a separate commit.

1. **Scaling up** (`llimage.cpp`, commit "scaling up, a row with no vertical blend..."). Linden Lab's port of imlib2's
   scaler blended a pixel with itself where imlib2 blends it with the next one, so the last row or rows of an image
   scaled up on both axes had no horizontal interpolation. 17,794 of 82,223 checked cases change, all scaling up on both
   axes. It applies, for example, to textures expanded to a power of two on upload.
2. **Color-mapped run-length TGA** (`llimagetga.cpp`). Flipped whatever the origin, so a bottom-origin file (the TGA
   default) loaded upside down.
3. **Convolution filters with a stencil** (`llimagefilter.cpp`). The last row used row 0's stencil alpha; in the
   shipped Focus, Lightleak, Miniature and Toycamera filters the bottom row of the snapshot now gets its own.
4. **Linearize on a nearly black snapshot** (`llimagefilter.cpp`). When more than 99 % of the picture (with the
   shipped tails) sits at the darkest level or the one above, there is no range to stretch: the picture used to turn
   white, or, past that, the filter read before its table. It is now left as it is, as other autocontrast tools do.
   22 shipped filters use linearize, among them Autocontrast, Linearize and Focus.

## Removed: no callers by name in `indra`

- `LLImageRaw`: `makeAlpha`, `contractToPowerOfTwo`, `tint`, `composite`, the `addEmissive` family,
  `compositeScaled4onto3`, `compositeUnscaled4onto3`, `copyLineScaled`, `compositeRowScaled4onto3`, `fastFractionalMult`.
- `LLImageFormatted`: `isDecoding`, `isDecoded`, `mDecoded`; `calc_download_priority`.
- `LLImageDXT`: `getMipData`, `setFormat`, `convertToDXR`, `isCompressed`, `getFileFormat`, `extractMip` and the
  explicit-mips path, `formatOffset` (declared, never defined).
- `LLImageJPEG`: `setEncodeQuality`, `getEncodeQuality`. `LLImageDimensionsInfo`: `mData`, `getData`, `read_short`.
  `LLImageFilter`: the red, green and blue histograms (computed, never read).
- The Boost.PP unrolling of the scaler, replaced by plain loops: same output byte for byte over 82,223 cases before the
  image change above.

## Tests added

`llimageworker` is now an integration test against the real library (it ran on stubs, which a sanitizer build that
checks dynamic types cannot link). New integration test `llimageformats`: TGA, BMP, DXT, JPEG and PNG files built in
memory, well-formed and malformed, the scaler against digests of its output, and the filters on thin and nearly black
images and the last row of a stencilled convolution. Both run under ASan, UBSan, LSan and TSan in the analysis, and in
every viewer build that runs tests (the build named the old unit-test target until the audit).

## Part 2: style

The 95 clang-tidy findings left in the baseline after part 1, rewritten one family per commit (one commit has two). The commits whose subject
ends in "(style)" change only how the code is written, and the analysis compares their compiled code before and after;
the others change the code and are read line by line.

Four commits were meant as style but the identical-code check could not prove them, so they carry no tag and were read
line by line. Part 1 had already landed, so they stay in this pull request instead of moving to it.
- `modernize-use-using`: the machine code is the same, but `setStencil` and `filterScreen` have new link names, since
  a C++ function's link name carries its enum's tag name (`e_stencil_shape` becomes `EStencilShape`). Nothing else used
  the old names.
- `modernize-loop-convert`: GCC compiles the range-for loops differently. They visit the `F32[3][3]` kernel in the same
  order, so every value and sum is the same.
- `bugprone-switch-missing-default-case`: GCC lays out the BMP encoder's channel switch differently with the empty
  default. Every channel count reaches the same code.
- The audit's comment fixes: the codec files are not built into llimage, so the check cannot compare them. They change
  comments and one test message.

| Family | Count | How |
|---|---|---|
| `modernize-use-nullptr` | 30 | `NULL` and a pointer `return 0` become `nullptr`. |
| `modernize-use-designated-initializers` | 11 | The extension table and the PNG read and write records name their fields. |
| `modernize-use-using` | 6 | Four `typedef enum e_x { ... } EX;` become `enum EX { ... };` (the `e_x` tags had no other use); two `typedef`s in the decode pool become `using`. |
| `modernize-return-braced-init-list` | 6 | `getExtension()` returns `{"bmp"}` and so on. |
| `modernize-loop-convert` | 6 | The filter's 3×3 kernel loops walk rows and values with range-for. |
| `bugprone-switch-missing-default-case` | 4 | An empty default that says why nothing else arrives. |
| `modernize-use-default-member-init`, `-auto`, `-bool-literals`, `-override`, `-equals-default`, `-scoped-lock`, `-ranges` | 10 | As the fix-it writes them; the decode request's two flags start `false` in the class. |
| `bugprone-empty-catch` | 1 | Marked with its reason: a throwing diagnostics callback must not replace the original allocation failure. |
| `bugprone-signed-char-misuse` | 13 | Not style: an image's channel count becomes a `U8`, as `LLImageGL::getComponents` already is (12 findings), and `calcDataSize` reads the default discard level of -1 as full size instead of shifting by -1 (1 finding). clang-tidy's option for integer aliases cannot help: it only knows `typedef`, and `S8` is a `using`. |
| `cppcoreguidelines-pro-type-member-init`, `performance-unnecessary-value-param` | 7 | Not style: the JPEG error managers and DXT headers are value-initialised; `executeFilter` moves its pointer. |

Found by the audit of part 2: `LLImageBMP::encode` wrote the header of an image outside 1 to 4 channels (a decoded
JPEG 2000 image can have up to 8) and left its pixels unwritten, so the file held whatever the buffer held. It now
refuses such an image, as the TGA encoder already did. A test covers it and `calcDataSize(-1)`.

Left in the baseline: `xup_yup` in the scaler (`modernize-use-default-member-init`), which the CI runner's clang-tidy
flags although the constructor computes it from its arguments; clang-tidy 22 does not.

clang-tidy 22 has checks the CI runner's version lacks. On llimage it reports 293 C-style casts, 6 uses of `setjmp` (the
libjpeg error handling, which needs them), 2 functions that may let an exception escape and one static initialiser
that may throw. They are not in the baseline yet; they will be when the runner's clang-tidy moves on.

## Open for the owner

- **DXT reader.** Nothing in the viewer writes these files, but a URL or cache file ending in
  `.dxt` or `.mip` still reaches the reader. It is now safe. Removing it (the two extensions would map to no codec) is
  simpler; it is a behaviour change, so it is the owner's call.
- **Codec libraries.** `llimagej2coj` is not built when neo-j2k is the codec, so the analysis cannot see it until it is
  configured with `USE_NEOJ2K=OFF` or retired. `llimagej2cneo` has 14 clang-tidy findings (mostly `override` and
  `nullptr`) and one MSVC stack-size warning; it gets its own `clean/llimagej2cneo` branch.
- **`LLImageFilter::executeFilter`** writes the image under a shared lock (Firestorm's FIRE-34564 change, made to avoid
  a lock conflict). Filters run on the main thread on a snapshot image that nothing else uses, so no race is known; left
  as it is.
- **`TextureNewByteRange`.** `LLImage::sUseNewByteRange` is set from this setting and never read: the setting does
  nothing. It belongs to the newview pass.
- **`appendData`.** A failed reallocation now drops the appended chunk with a warning (it overflowed the heap). Its three
  callers in newview append once, so the image is short and its decode sees a cut file; it returns nothing to check.
