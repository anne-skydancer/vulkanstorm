<!-- SPDX-License-Identifier: GPL-3.0-or-later -->

# llprimitive: what the cleanup found

Cleanup pass, part 1 (bugs and safety), branch `clean/llprimitive` on release-clean eab8ffd0ca7, 2026-12-08. Sources: a
read of every file of `indra/llprimitive` (41 files), and the analysis run on the base (48101849602). Every case is
Linden Lab or Firestorm code unless it says otherwise.

As the owner decided on 2026-12-03, these fixes stay on release-clean: they are not hotfixed onto the shipping lines,
and the clean code is tested in world once, when the whole pass is done.

"Test n" is a test of `INTEGRATION_TEST_llprimitive_safety` (`tests/llprimitive_safety_test.cpp`). The Collada loader
(`lldaeloader.cpp`) cannot be linked into a test without the Collada package, so its fixes have no test; they are
read-checked and compiled by every CI build.

## Crashes and undefined behaviour

| Where | What went wrong | Fix |
|---|---|---|
| `llprimitive.cpp` `packTEMessage(LLDataPacker&)` | Unlike the message version it did not stop at 45 texture entries, so an object with more faces wrote past the end of ten stack arrays (and `face_index` is an `S8`). | The same `llmin(num_tes, MAX_TES)` as the message version. Test 5. |
| `llprimitive.cpp` `parseTEMessage` | The size from `getSizeFast` can be one of the negative "block or variable not in message" codes; the code then wrote `packed_buffer[size]` before the start of the buffer. | A size of zero or less is "no texture entries". |
| `llprimitive.cpp` `unpackTEMessage(LLDataPacker&)` | Kept the material ids in a `static` array shared by every caller and thread, so two objects unpacked at once overwrote each other's ids. | One local `LLMaterialID`, set per face. |
| `llprimitive.cpp` `LLLightParams`, `LLReflectionProbeParams`, `LLFlexibleObjectData`, `LLSculptParams`, `LLLightImageParams`, `LLExtendedMeshParams`, `LLRenderMaterialParams` `unpack` | Ignored every return value of the data packer, so a short packet used uninitialised locals (and `LLRenderMaterialParams` resized to the announced count of up to 255 entries with uninitialised `te_idx`). Always reported success. | Locals start at 0, every read is checked, nothing is stored and `false` is returned on a short packet. Test 16. |
| `llprimitive.cpp` `LLSculptParams::fromLLSD` | The sculpt type was narrowed to a byte, so 257 became the valid type 1. | A value outside 0..255 is refused. Test 17. |
| `lltextureanim.cpp` `unpackTAMessage(LLDataPacker&)` | `size` was uninitialised when the read failed and the return value was ignored. | A failed or short read is a "no animation" block. A size of 0 is kept as it arrives: the viewer handles it on purpose (`llviewertextureanim.cpp`, which skips an animation of size 0). Test 15. |
| `llprimtexturelist.cpp` `setSize` | Shrinking to 0 ran `for (index = current-1; index >= 0; --index)` on an unsigned index: it never ends and reads before the array. | Counted down to `> new_size`. Test 1. |
| `llprimtexturelist.cpp` `copyTexture` | When the new entry was the entry being replaced (`setTE(i, *getTE(i))`), it was deleted before it was copied. | Copy first, then delete. Test 2. |
| `llprimtexturelist.cpp` `copy`, `take` | A list copied or taken from itself deleted what it was about to copy. | Both return when `this` is the other list. Test 3. |
| `llmaterialid.cpp` `parseFromBinary`, `LLMaterialID(const LLSD&)` | Only an `llassert` checked the size of the network binary; in a release build a short or empty binary was read 16 bytes. | A binary that is not 16 bytes is refused with a warning and the id stays null. Test 9. |
| `llmaterialid.cpp` `asString`, `compareToOtherMaterialID` | Read the byte array through `const U32*` (misaligned, strict-aliasing violation). | `memcpy`, the same values. Test 9. |
| `llmaterial.cpp` `fromLLSD` | The materials capability comes from the region. A missing or mistyped field stopped the viewer (`LL_ERRS`). The alpha mode was cast to a byte without a range check and is used as a shader index in newview (`getShaderMask`), as were the exponent, environment intensity and cutoff. | Every field is checked first; a bad definition is refused with a warning and the material stays the default one. The alpha mode must be 0..3, the other bytes 0..255. Test 10. |
| `llmaterial.cpp` `getHash` | Hashed the raw bytes of the object after `sizeof(LLRefCount)`: padding, and (where the base's tail padding is reused by the first member) possibly the start of `mNormalID` were not what they seemed. | Hashes the fields, packed. The hash is only a batching key in newview (`llvovolume.cpp`), so changing its value is harmless. Test 11. |
| `llmaterialtable.cpp`, `.h` | The `LLMaterialTable(U8)` constructor left the three sound matrices uninitialised while the destructor deletes them; the class owns raw arrays and `new`ed infos and could be copied; `isCollisionSound` dereferenced a null matrix. | Member initialisers `nullptr`; copy and assignment are `= delete`; a null matrix gives `false`. Test 12. |
| `llmediaentry.cpp` `fromLLSDInternal` | The width and height were narrowed to `U16` before the bounds check, so 65636 passed as 100 and -1 as 65535 (which the check happened to catch). | The `S32` value is checked, then narrowed. Test 7. |
| `llmediaentry.cpp` `pattern_match` | The whitelist comes from the region. The pattern was turned into a regular expression with no handler (a bad pattern threw out of the media code), and patterns such as `*a*a*a*a*a*b` took exponential time on a long URL. | A small linear matcher with the same language (`*` matches any run, the rest is literal, ASCII case folded, an empty pattern matches everything); no regular expression, so no exception and no blow-up. Tests 8 and `llmediaentry_test` 15. |
| `lltextureentry.cpp` `getVersionFromMediaVersionString` | `substr(prefix.length(), found)` used the position of the slash as a length, which is only right when the prefix starts the string. | The digits run from the end of the prefix to the slash. Test 6. |
| `llgltfmaterial.cpp` `applyOverrideLLSD` | The `tex` array comes from the region and was copied into the five texture slots with no limit: any longer array wrote past the `std::array`. The alpha mode was cast to the enum unchecked. | At most `GLTF_TEXTURE_INFO_COUNT` entries are used; an alpha mode outside opaque..mask is ignored and the previous mode kept; a metallic, roughness or cutoff value that is not finite is ignored. Tests 13, 14. |
| `llmodel.cpp` `addFace` | An empty face, or a ninth face, stopped the viewer with `LL_ERRS` while importing a user's model file. | Refused with a warning and reported by the return value (`bool`); `llmodelpreview.cpp`, the only caller, adds the material only when the face was added, so faces and materials stay paired. Test 19. |
| `llmodel.cpp` `Decomposition::asLLSD` | Started from `mHull[0][0]` when the hull list was not empty, even if its first hull was; and from `mBaseHull[0]` when it might be empty. | The first point of the first hull that has one, else of the base hull; with none, an empty LLSD is returned. |
| `llmodel.cpp` `Decomposition::asLLSD` (found in review of this PR) | With the first-point fix alone, an empty hull among the others was written as a hull size of 0, which `fromLLSD` reads as 256 points: the load failed or shifted the vertices of the later hulls. | Empty hulls are left out of both the hull list and the positions, so the file reads back with the same non-empty hulls; a decomposition without empty hulls is written byte for byte as before. Test 18 is a write and read round trip (hull count, vertex counts, positions). |
| `llmodel.cpp` `writeModel` | `high` was dereferenced for the SLM material list although it may be null (clang-analyzer). | `&& high`. |
| `llmodel.cpp` `updateHullCenters` | Divided by the size of an empty hull (NaN centres). | An empty hull has a zero centre. |
| `llmodelloader.cpp` `isAlive` | Returned `*iter == loader` after the search, dereferencing `end()` when the loader was not in the list. | `iter != end()`. |
| `llmodelloader.cpp` `loadFromSLM` | `model[LOD_HIGH][idx]` with `idx` from the file, no range check and no check for an empty list. | An index that is negative or out of range is refused with a warning (nothing is loaded for it). |
| `llmodelloader.cpp` `run` | The loader thread called `doOnIdleOneTime`, which appends to `gIdleCallbacks`, a list with no lock that the main thread walks every frame (a data race; the code had a todo for it). | The callback is posted to the main thread's work queue (`mainloop`); with no queue (tests) the old call is kept. |
| `lldaeloader.cpp` triangles, polylist, polygons | Indices, strides and array sizes come from a user's file and were trusted: out-of-range position, normal and texture indices read past the arrays; arrays with fewer than 3 floats; a partial last vertex; `getP()`, `getVcount()` and a source's float array null; polygons with no inputs divided by a zero stride; the polygon clamp `llclamp(i*3, 0, count)` still read `count+2`; more than 65535 unique vertices only had an `llassert`. | An empty `<triangles count="0">` with no index list is skipped without error (it must not fail the model). Offsets, array pointers and counts are checked up front (`dom_offsets_ok`), every index through `has_dom_entry`; a bad element is `BAD_ELEMENT` (the polygon normal and texture coordinates stay tolerant, as the code says FBX converters need). Overflow returns `VERTEX_NUMBER_OVERFLOW`. The polylist copied three whole float arrays by value; they are references now. |
| `lldaeloader.cpp` `processDomModel` | `bind_shape_matrix` read 16 values unchecked; `skin->getJoints()`, `getVcount()`, `getV()` could be null; the weights loop trusted the counts, the weight index and the vertex index; an odd position array stopped the viewer (`LL_ERRS`). | Checked; a skin without joints is a parsing error, bad counts end the weights, an odd position array drops the incomplete position. |
| `lldaeloader.cpp` `verifyController` | Dereferenced a chain of possibly null pointers (`getVertex_weights`, the first input's source, its technique and accessor, `getVcount`, `getV`). | Each is checked; the controller is refused. |
| `lldaeloader.cpp` translate, rotate, scale, matrix, colour | `domFloat3`, `domFloat4`, `domFloat4x4` and colour lists were indexed without checking their length (`extractTranslation*`, `processJointNode`, `processElement`, `profileToMaterial`, `getDaeColor`). | The element is skipped when it has fewer values than it needs. |
| `lldaeloader.cpp` `processElement` | A node that instances itself (directly or through others) recursed until the stack was gone. | A depth limit of 256 sets `badElement` and adds a warning. |
| `lldaeloader.cpp` `getElementLabel`, `getMaterials`, `profileToMaterial` | `std::string(getID())` and `std::string(getSymbol())` of a null C string; on Windows the leading-backslash loop ran past the end of an all-backslash path. | Null checks; `i != end`. |
| `lldaeloader.cpp` `OpenFile` | The models `loadModelsFromDomMesh` returned were raw pointers: the early `return false` for a model with an error, and every model that failed validation, leaked them. | Owned by `LLPointer`s right after the call. |

## Wrong results

| Where | What went wrong | Fix |
|---|---|---|
| `llprimitive.cpp` `setTE` | `mNumBumpmapTEs` is a `U8` that was only ever increased here (it is decreased in `updateNumBumpmap`, which `setTE` did not call), so after 256 changes `hasBumpmap()` could be false for a prim with bump maps, or true for one without. | Superseded in part 2: the bump count (`mNumBumpmapTEs`, `hasBumpmap`, `updateNumBumpmap`) was removed because nothing outside `llprimitive` called it, and `setTE` only copies the entry. Test 4 now checks the copy through `getBumpmap`. |
| `lltextureentry.cpp` | See `getVersionFromMediaVersionString` above: a version string with text before the prefix read as version 0. | Test 6. |

## Removed code

Removed in part 2 (see "Part 2: style"): the commented-out `matchMaterialOrder` block in `llmodel.cpp` and `llmodel.h`
(it carried Firestorm `<FS:Beq>` FIRE-30965 markers), `validTE` and `mNumTEs` in `llprimitive` (`mNumTEs` was never set,
`validTE` had no caller), and `hasBumpmap`, `mNumBumpmapTEs` and `updateNumBumpmap` (no caller outside `llprimitive`).

## Fix-it families in part 1

`override` on the network parameter classes (`pack`, `unpack`, `operator==`, `copy`), on `LLPrimitive`, `LLModel`,
`LLModelLoader` and `LLDAELoader`, on the Collada error handler; `= delete` on `LLMaterialTable`; default member
initialisers (`nullptr` in the material table, `mHullPoints`, the render material entry); `const&` instead of
by-value copies of the polylist arrays; the loader callback posted as a lambda rather than a `boost::bind`.

## Tests added

`INTEGRATION_TEST_llprimitive_safety`, tests 1 to 19, registered under `if (LL_TESTS)` in
`indra/llprimitive/CMakeLists.txt` and in CI's viewer-build action (built and run on every non-Release build), and
`llmediaentry_test` test 15 (the whitelist matcher).

## Analysis

The base run (48101849602): clang-tidy 491, MSVC `/analyze` 14 (all C6246, shadowed variables), ASan + UBSan 2 and
TSan 1, all three of the build kind, so the run was red before any change:

- The unit test `PROJECT_llprimitive_TEST_llprimitive` did not link under the ASan + UBSan build. It replaces
  `LLTextureEntry`, `LLPrimTextureList` and the message system with stubs, so their type information is not linked;
  the UBSan vptr check refers to it, and satisfying it pulls in the real `message.cpp`, which the stubs duplicate.
  Fixed in `indra/llprimitive/CMakeLists.txt`: this one test is built with `-fno-sanitize=vptr` on Linux. The real
  classes are checked with every sanitizer check on by `INTEGRATION_TEST_llprimitive_safety`; no test is excluded from
  any job.
- The integration tests link llrender and load `libSDL2-2.0.so.0` when they start; the analysis setup had no SDL2
  runtime (TSan job). Fixed in `.github/actions/analysis-setup/action.yml`: `libsdl2-2.0-0` is installed.
- LeakSanitizer then found a leak in the existing unit test (`llprimitive_test.cpp` test 4 never deleted what
  `LLPrimitive::createPrimitive` returned); the test deletes it now.

With those, both planned test binaries run in the ASan and TSan jobs, and ASan and TSan report nothing.
`.github/analysis/baseline/llprimitive.json` (clang-tidy 451, MSVC 14) holds what is left for part 2. Most of it is style
(modernize, readability, performance, cppcoreguidelines), but it also holds eight bug-class clang-tidy findings, each
triaged and left as it is:

| Finding | Verdict |
|---|---|
| `bugprone-inc-dec-in-conditions`, `llmodel.cpp` (two, `++iter_up`, `--iter_down` after `&&`) | False positive: `&&` orders the evaluation and the iterator is checked first. Part 2 may split the condition. |
| `bugprone-switch-missing-default-case` (`llmodel.cpp`, `llmodelloader.cpp`, `llprimitive.cpp`) | Style: the switches cover their enum; a `default` adds nothing. |
| `bugprone-unintended-char-ostream-output`, `llprimitive.cpp` (three) | Log text only: a `U8` printed as a character next to its numeric value (`legacy [...]`). Part 2. |
| `bugprone-unused-local-non-trivial-variable`, `llgltfmaterial_templates.h` (`uri`) | A dead variable; no behaviour. Part 2. |
| `clang-analyzer-core.NullDereference`, `llmodel.cpp` `LLMeshSkinInfo::updateHash` | False positive: `src` is null only when the list is empty, and then the loop count is 0. The guard is an earlier hotfix and a script in CI (`test_render_path_fixes.py`) pins its text, so it is left as it is. |
| `clang-analyzer-optin.cplusplus.VirtualCall`, `llgltfmaterial.cpp:149` (`operator=` calls `updateTextureTracking`, reached from the copy constructor) | **Real, narrow. Fixed in PR #640.** `LLGLTFMaterial(const LLGLTFMaterial&)` runs `*this = rhs`, which calls the virtual `updateTextureTracking()` while the object is only a base, so the call resolved to the empty base version and `LLFetchedGLTFMaterial`'s override (registering the material with `LLLocalBitmapMgr::associateGLTFMaterial` per tracking id) never ran. The one copy construction of a fetched material is `llviewerobject.cpp:6094` (`new LLFetchedGLTFMaterial(*base_material)`, a face's render material): it kept the tracking ids but was not registered, so a render material built without an override carrying local textures was not updated when the user changed the file. Only the local-texture preview (textures from the user's disk) is concerned, nothing on the network path. Fix: `LLFetchedGLTFMaterial` has a copy constructor (member-wise as the implicit one, except that the set of texture entries starts empty) that calls `updateTextureTracking()` once built. `LLTextureEntry` now keeps that set current for its render material (`setGLTFRenderMaterial`, destructor). Registration is idempotent (`LLLocalBitmap::addGLTFMaterial` skips a listed material; the list holds a reference and is pruned at the next sweep). The other copies are assignments on finished objects, or base `LLGLTFMaterial` copies that never register by design (`lltextureentry.cpp:127` override copy, `llmaterialeditor.cpp:2399` asset copy). The analyzer may still report the base-class call at `operator=` from the base copy constructor: it is harmless, since the base version is empty and the derived copy constructor registers afterwards. Covered by llprimitive tests for `applyOverride` and for the texture-entry bookkeeping; the copy constructor itself is not covered by a test and has not been run in world. |

Fixed in this pass and gone from the baseline: `bugprone-too-small-loop-variable` (the `S8 face_index`),
`bugprone-unhandled-self-assignment` (`LLMaterialID::operator=`), and the virtual call in the `LLTextureAnim`
constructor.

## Notes not fixed

- **Fixed in PR #640 (decided 2026-12-08).** `LLGLTFMaterial::applyOverride` did `mTrackingIdToLocalTexture.insert(it, it)`, an empty range that copied nothing. It now copies the override's whole map, the override winning for a key in both maps, so local textures follow an override. Visible effect: a face whose override carries local textures now gets a different `getHash()` and batch key; materials without local textures hash and render as before. Not run in world.
- **Decision for the owner (in-world check).** The mesh loader callback now runs through the main thread's work queue
  instead of the idle-callback list. Same thread, same order of effects; the callback may run a frame later or earlier
  than before. To be seen once in the in-world check (a model upload preview).
- `LLMeshSkinInfo::fromLLSD` appends to its vectors if called twice on the same object; not proven to happen.
- `addVolumeFacesFromDomMesh`'s result is ignored by `loadModelsFromDomMesh`, and a polylist or polygons failure does
  not set the model's status (a triangles failure does).
- `LLModel::setVolumeFaceData` reads rounded-up sizes from its source buffers; callers pass buffers that are large
  enough today.
- `Decomposition::asLLSD` stores a hull's point count in a byte, so a hull of more than 255 points is written
  truncated (the reader refuses it); a hull is limited to 256 points by the physics cooker.
- `LLModelLoader::isAlive` is protected, so it has no test.

## Part 2: style

The clang-tidy baseline of part 1 (451 findings) and the 14 MSVC `/analyze` findings (C6246), rewritten one family per
commit, plus the dead code part 1 listed. After this pull request the clang-tidy baseline holds the two analyzer
findings triaged above (the `NullDereference` in `LLMeshSkinInfo::updateHash` and the `VirtualCall` in
`LLGLTFMaterial::operator=`), and the MSVC baseline is empty. No behaviour changes. The commits whose subject ends in
"(style)" are proven by the identical-compiled-code check; the others are read line by line.

| Family | Count | Commit |
|---|---|---|
| `modernize-use-nullptr` | 89 | style |
| `modernize-use-auto` | 120 | style, except the 18 declarations in `LLDAELoader::processDomModel`: the analysis found that one function's compiled code differs after them, so they are their own untagged commit. The changes are type-identical (`daeSafeCast` returns `T*`, `cbegin()` on a non-const container gives the same `const_iterator`, casts keep their types); the cause of the codegen difference was not isolated, and the cause guessed in that commit's message is unverified |
| `modernize-use-using` | 29 | style; the four `typedef enum`s are a separate commit (below) |
| `modernize-return-braced-init-list` | 4 | style |
| `modernize-redundant-void-arg` | 2 | style |
| `modernize-raw-string-literal` | 1 | style |
| MSVC C6246 (a local hides an outer local) | 14 | style: the inner variable is renamed |
| `modernize-use-override` | 1 | style |
| `modernize-use-equals-default` | 11 | not style: a defaulted constructor or destructor is not user-provided, and an inline default can change the deduced exception specification. `~LLMaterialID` is defaulted in the header so that the class stays trivially destructible-able (`performance-trivially-destructible`). All classes have only class-type members |
| dead code | n/a | not style: `hasBumpmap`, `mNumBumpmapTEs` and `updateNumBumpmap` (nothing outside `LLPrimitive` used them: grep over newview, settings, XUI, LEAP and scripts), `validTE`, `mNumTEs`, and the commented-out `matchMaterialOrder` block. `setTE` only copies the entry now; test 4 checks the copy |
| `modernize-use-default-member-init` | 27 | not style; written by hand where the fix-it left empty initialiser lists |
| `cppcoreguidelines-pro-type-member-init` | 52 | not style: members and local `LLVector4a` / `LLMatrix4a` start at zero. `LLTEContents` keeps its uninitialised arrays with a NOLINT and a reason (about 4.8 KB zeroed for every object update). |
| `modernize-loop-convert` | 49 | not style: range-for loops, names chosen by hand, `const auto&` where the body only reads |
| `modernize-use-emplace` | 14 | not style |
| `modernize-use-ranges` | 5 | not style: written by hand |
| `modernize-pass-by-value`, `modernize-avoid-bind` | 8 | not style |
| `performance-unnecessary-value-param`, `performance-unnecessary-copy-initialization` | 17 | not style. `LLPrimitive::setTEMaterialParams` stays by value with a NOLINT: it is virtual and `LLViewerObject` overrides it with that signature |
| `performance-faster-string-find`, `modernize-macro-to-enum` | 7 | not style (four string finds, including the `'-'` search in `llmaterialid.cpp`, and three macros) |
| the four `typedef enum`s | 4 | not style: `enum eName { ... };`; `eTexGen` keeps its `e_texgen` tag, which newview uses |
| `bugprone-switch-missing-default-case` | 3 | not style: the analysis found `LLModelLoader::loadFromSLM` compiled differently with the `default:` |
| `bugprone-inc-dec-in-conditions` | 2 | not style: the iterator is stepped first and tested after; same evaluation |
| `bugprone-unintended-char-ostream-output`, `bugprone-unused-local-non-trivial-variable` | 4 | not style: the log text is unchanged (`static_cast<char>`), and an unused string in `LLGLTFMaterial::setFromTexture` is removed |

Not changed: the unit test's stub of `LLPrimTextureList::setMaterialParams` follows the new signature, and the safety
test's test 4 now checks `setTE`'s copy through `getBumpmap` instead of the removed bump count.

Left in the baseline, as triaged in part 1: `clang-analyzer-core.NullDereference` (`LLMeshSkinInfo::updateHash`, a
false positive whose guard `test_render_path_fixes.py` pins) and `clang-analyzer-optin.cplusplus.VirtualCall`
(`LLGLTFMaterial::operator=`, fixed in #640; the analyzer still reports the base copy constructor).

## Part 2 follow-up: DAE model sort

Found by the audit of part 2 (#641); the bug is older than the cleanup. `ModelSort` in `lldaeloader.cpp` ordered the
models of an import with `lhs.submodel < rhs.submodel || compareInsensitive(lhs.label, rhs.label) < 0`, which is not a
strict weak ordering: (submodel 0, "Chair") and (submodel 1, "Benchb") were each "less" than the other.
`std::ranges::sort` with such a comparator is undefined behaviour (an unpredictable order; libstdc++'s unguarded
insertion can read out of bounds). It happens for a .dae with several objects where a split object's name sorts before
another object's name (for example a split "Alpha" next to "Zed"). An object is split when it has more than 8
materials; the pieces are named base + 'b', 'c', and so on. The comparator is now `LLModelSort` in `llmodel.h`: submodel ID first, and only
when equal, the label without regard to case. Pairs with equal submodel IDs, and every pair the old rule ordered
consistently, come out as before. Test 21 checks it.
