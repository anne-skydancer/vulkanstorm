<!-- SPDX-License-Identifier: GPL-3.0-or-later -->

# llinventory: what the cleanup found

Cleanup pass, part 1 (bugs and safety), branch `clean/llinventory` on release-clean 8cb1bdf309d, 2026-12-05. Sources: a
read of every file of `indra/llinventory`, the analysis run on the base (47458607817) and clang-tidy 22 locally. Every
case is Linden Lab code unless it says otherwise.

As the owner decided on 2026-12-03, these fixes stay on release-clean: they are not hotfixed onto the shipping lines,
and the clean code is tested in world once, when the whole pass is done.

## Crashes and undefined behaviour

| Where | What went wrong | Fix |
|---|---|---|
| Legacy text readers: `llpermissions.cpp`, `llinventory.cpp`, `llsaleinfo.cpp`, `llnotecard.cpp` | Task inventory, permissions, sale info and notecards come from the network and were read with `sscanf("%d")` and `("%x")`, which are undefined when the number does not fit. `group_owned` was read as `%d` into a `U32` (MSVC C6340). | `lllegacyparse.h`: `read_s32` and `read_hex_u32` (`std::from_chars` after the same leading white space and sign) read well-formed text exactly as `sscanf` did and refuse an overflow, a negative hexadecimal value or text that is not a number, leaving the value unchanged. A mask that does not parse still reads as no permissions. Test 25. |
| `lllandmark.cpp` `constructFromString` | The position was read with `%f` and `%lf`: "nan" and "inf" were accepted, an overflowing value became infinity, and the decimal separator followed the C locale. | `read_finite` (`std::from_chars`, the same in every locale) refuses a value that is not finite; such a landmark is a bad block, as an unreadable one already was. Test 26. |
| Enums cast from network bytes: `LLAssetType::EType`, `LLFolderType::EType`, `LLInventoryType::EType`, `LLSaleInfo::EForSale`, `LLParcel::ECategory`, `LLParcel::ELandingType` | Without a fixed underlying type, a value outside the enumerators' range is undefined. | `: S32`; the size is unchanged. |
| `llinventorytype.cpp` `InventoryEntry` | Took its asset types as C varargs, counted by an `int` and read with a `U8` loop variable, so a wrong count read past the arguments. `DEFAULT_ASSET_FOR_INV_TYPE` was zero-filled up to `AT_COUNT`, so a new asset type defaulted to `IT_TEXTURE` silently. | An `std::initializer_list<LLAssetType::EType>`; the table is sized by its initialiser and checked against `AT_COUNT` with a `static_assert`. |
| `llsettingssky.cpp` `getRayleighConfig`, `getMieConfig`, `getAbsorptionConfig` | Took the first layer of an array that validation accepts empty, reading past its end. | An empty array gives an empty layer. Test 31. |
| `llsettingssky.cpp` layer validators | Three copies of one function. For a layer that is neither a map nor an array, each validated the whole profile as one layer (which rewrites the array into a map of defaults) and returned the result map converted to `bool`, which is true. Two of the three printed the errors where they meant the warnings. | One `validateLayers`, which keeps that behaviour exactly (with a warning), so no stored sky changes, and prints the warnings. Test 80. |
| `llsettingssky.cpp` `get_float` | Left the legacy flag unchanged when the value was in the main map, so a new sky read an uninitialised `bool`. | Clears the flag, as `get_color` does; the scalar members have default values. |
| `llsettingsbase` `replaceSettings(ptr)`, sky and water overrides, sky `blend` | The day-cycle blenders in newview keep null initial and final settings when their track has no frames; an update then replaced the target with a null pointer, dereferenced in the base and again in the overrides. Settings of another type also crashed the overrides, and the sky's `blend` dereferenced a null end in its type assert in RelWithDebInfo. | A null or foreign replacement is refused with a warning and the settings are kept; the sky's `blend` relies on its cast, as the water's does. Test 32. |
| `llsettingsbase` blender `reset`, `triggerComplete` | `reset` used the new initial setting without checking it and warned about the old one; `triggerComplete` checked `mTarget`, then called `mTarget->update()` unchecked. | Both check what they use; `triggerComplete` holds the blender first. |
| `llsettingswater.cpp` `blend` | Checked a `static_pointer_cast` for null, which cannot catch a sky. | `dynamic_pointer_cast`, as the sky does. |
| `llsettingsdaycycle.cpp` `getUpperBoundFrame`, `getLowerBoundFrame` | No range check on the track, and the search's `end()` was dereferenced for an empty track. The only caller asks only while it shows keyframes. | The given position is returned, with a warning. Test 30. |
| `llnotecard.cpp` export | A missing embedded item was counted but not written, so the reader expected one item block more and refused the notecard. The text length was passed to `%d` as a `size_t`. | The count is the number of items written, and the blocks are numbered as written (the reader uses an item's position); the length is streamed. Tests 27, 62. |
| `llnotecard.cpp` import | The text was read into a `new[]` buffer and assigned as a C string; the embedded-items reader jumped to its error exit with `goto`. | A `std::string`, still ending at its first NUL; the item reader returns on errors. |
| `llsaleinfo.cpp` `getCRC32`, `accumulate` | A sale type from the network times 0x07073096 overflowed a signed `int`; the summed price of a selection overflowed `S32`. | Unsigned arithmetic, which wraps; the sum saturates. Test 28. |
| `llinventory.cpp` `unpackMessage` (item and category) | The type and date locals were read uninitialised when the field was missing. | Initialised to 0. |
| `llpermissions.cpp` `importLegacyStream` | A 17 KB line buffer on the stack (MSVC C6262). | On the heap. |
| `lllandmark.cpp` region-handle reply | Each callback ran while still stored in the map and was erased afterwards, so a callback that changed the map ran against an entry the loop then erased. | The callback is moved out and erased, then called. |
| Uninitialised fields: `LLParcel`, `LLPermissions`, `LLAggregatePermissions`, `LLCategory`, `LLInventoryItem`, `LLInventoryCategory`, `LLSettingsWater`, `LLLandmark::CacheInfo` | Some constructors left them for `init()` (cppcoreguidelines-pro-type-member-init). | Default member initialisers; the enums start at the values `init()` assigns. |
| `llcommon`: `HBXXH128::digest`, `LLUUID::operator^=`, `getCRC16`, `getDigest64` | Found by the ASan job of the base run, from `LLInventoryItem::generateUUID`: the 16-byte UUID array, which may sit at any address, was written and read through `U64`, `U32` and `U16` pointers (misaligned, and a strict-aliasing violation). | `memcpy` (the same bytes and machine code on x86); `mDigest` is `mutable` instead of written through a cast. New `lluuid` test of llcommon. |

## Wrong results

| Where | What went wrong | Fix |
|---|---|---|
| `llinventory.cpp` legacy names and descriptions | An empty value ("name\t\|") fails the last `sscanf` conversion, which left the line's first read, "\|", in the buffer (MSVC C6031: result ignored). Items patched that afterwards; objects and categories did not, so an empty category name came back as " ". | The conversion count is checked and a value that fails on its "\|" reads as empty, which also replaces the items' patch; a line without a tab keeps its first word, as before. Tests 29, 43. |
| `llinventory.cpp` `LLInventoryCategory::importLLSD` | The "favorite" branch was a separate `if` without a return, so it fell through and reported the label as unknown. | Part of the `else if` chain, returning true. Test 29. |
| `llsettingsdaycycle.cpp` `moveTrackKeyframe` | Stored the keyframe at the clamped and at the given position, so a move outside 0..1 left a keyframe outside the day. | Only the clamped one. Test 30. |
| `llsettingsdaycycle.cpp` `defaults` | Built eight frames per track but kept only the last keyframe. Its one caller (the legacy preset import) replaces name, tracks and frames, so nothing showed. | Builds what it describes: one water and one sky frame at 0, once. |
| `llsettingsdaycycle.cpp` `setSettingsFrames` (owner's audit) | A track's 100 % keyframe read before its 0 % keyframe was kept at 0.0 (to be moved to the end later). When the real 0 % keyframe then arrived, the code logged that the 100 % frame was dropped but left it in the track, so with `validate_frames` (`LLSettingsVODay::buildFromLegacyMessage`) it collided with the 0 % keyframe and moved it forward. | The stored 100 % frame is erased when the 0 % frame arrives. Test 86. |

## Cost

- The sky, water and day-cycle validation lists were filled lazily into a mutable static (a race if two threads asked
  first) and returned by value, so every `validate()` copied some forty validators, each with a `std::function` and its
  `LLSD` limits, and newview copied them again. Each list is a function-local `static const` built once and returned
  by reference; the 60 `boost::bind` calls are lambdas made by `Validator::floatRange`, `vectorMinMax` and
  `stringLength`, and the verifiers take their limits by `const&`. Test 31.
- The skip, slerp and parameter-map sets are returned by reference instead of copied on each blend (every frame of a
  transition). `getSettingsNearKeyframe` searched a copy of the whole track.
- Strings, `LLSD`, `std::function` and `shared_ptr` values that constructors and setters store are taken by value and
  moved; `accumulatePermissionSlamBits` compares by reference.
- `LLParcel::getTotalRent` floors a float as a float.

## Removed code

No caller by name anywhere in indra, tests included:

- `lleconomy`: `LLRegionEconomy`, the observer list, `calculateTeleportCost` (which also cast a possibly negative or NaN
  float to `U32`), `calculateLightRent`, `print` and the fields nobody reads. `LLGlobalEconomy` keeps the OpenSim upload
  price and the Linux `LL_FAKE_UPLOAD_PRICE` test hook.
- `lltransactionflags.cpp`: the transfer-message builders, `append_reason`, the `is_tf_*` tests and their constants.
  `pack_transaction_flags` and its two flags are `constexpr` in the header.
- `LLParcel`: the server-side functions (sale timer and completion, media reset timer, AABB extension, pass expiry,
  access-entry import and pack, ownership and action strings, overrides, `clearParcel`, `setArea`, `setDiscountRate`,
  `allowTerraformBy`, `isBuyerAuthorized`, `getAdjustedRentPerMeter`), the free functions
  `ownership_status_to_string` and `ownership_string_to_status`, the members only they used (`mGraceExtension`,
  `mIsDefaultDayCycle` and others) and the `EAction` enum.
- `LLLandmark::setRegionHandle` and the "local region" shortcut it would have filled, so `mLocalRegion` was never set.
- Settings: `replaceWith`, `replaceWithSky`, `replaceWithWater`; the sky's `getColor`, `getFloat`,
  `getAmbientColorClamped`, `clampColor`, `getHazeColor` (and the haze colour computed on every update for it),
  `mLightDirection`, `sNameToUniformMapping`; the validators `verifyColor`, `verifyVector`, `verifyVectorNormalized`,
  `verifyQuaternion`, `verifyIntegerRange`; the water's empty `getParameterMap` override; `LLSettingsDay`'s and
  `LLSettingsVODay`'s default constructors and `buildDefaultDayCycle`.
- The macros `SETTINGS_OVERRIDE` (always `override`) and `PTR_NAMESPACE` (always `std`).
- Commented-out code in `lluserrelations` and the sky's legacy haze list.
- After the deep inspection: `LLPermissions` `packMessage()`/`unpackMessage(LLSD)`, `setLastOwner`,
  `yesReallySetOwner`, `DEFAULT`; `LLAggregatePermissions::empty`; `LLSaleInfo` `packMessage()`/`unpackMessage(LLSD)`;
  `LLRelationship::DEFAULT_RELATIONSHIP` and `GRANTED_VISIBLE_MASK`; `LLSettingsBase::setLLSD` and the `setValue`
  overloads; the `VALIDATION_DEBUG` blocks; newview's unbuilt `llenvadapters`.

## Fix-it families in part 1

`override` and `= default` / `= delete`, by-value parameters that are moved and `const&` ones, range-based loops with
named bindings, default member initialisers, lambdas for `boost::bind`, braced validation lists instead of
`push_back`, the float `floor`, and `LLSettingsSky`, `LLSettingsWater` and `LLInventoryItem` constructors that name
the class whose method they call (clang-analyzer's VirtualCall: C++ calls that one during construction anyway).

## Tests added

inventorymisc tests 25 to 32, and the new llcommon `lluuid` test, as listed in the tables. After the deep inspection:
tests 40 to 45, 60 to 64 and 80 to 85 (the test group holds up to 100), test 32 extended, and `lluuid` test 4. CI's
viewer-build action now builds and runs `INTEGRATION_TEST_lluuid` and `INTEGRATION_TEST_inventorymisc`.

## Analysis

The base run (47458607817): clang-tidy 393, MSVC `/analyze` 11 (nine C6031 ignored `sscanf` results, C6262 and C6340),
ASan + UBSan 2 (the `LLUUID` stores above), TSan none; 172 tests pass under both sanitizers.

The run on this pull request (47490167656, at `b2df7a2`): ASan + UBSan none, TSan none, clang-tidy 100, MSVC
`/analyze` 2. The two MSVC findings are fixed here: C6246 (a range-for binding in `LLSettingsDay::getSettings`
hid the outer `settings`; it is `frame_settings` now) and C6054 (`region_id_str` in
`LLLandmark::constructFromString` is read only after a successful `%254s`, so it is always terminated; it starts
zeroed now so the analyser can see that). The clang-tidy findings are all style (`modernize-use-auto` 37,
`modernize-use-using` 35, `modernize-return-braced-init-list` 16 and 12 others), left for part 2.
`.github/analysis/baseline/llinventory.json` holds those 100 and nothing else.

## Deep inspection, 2026-12-05

After part 1, the owner asked for an independent inspection of the whole library (Fable, high effort). Six areas
(items and folders; permissions and sale; parcels, landmarks and notecards; settings base, day and water; sky; the
llcommon and newview edits) were each read three ways: a bug hunt in today's code, a comparison with the base, and a
check of how newview uses the area. Two verifiers tried to refute every finding, and a last reader per area looked for
what the others missed. 153 findings, about 90 distinct; most predate the cleanup. The branch's own auditor added nine.

Fixed in this pull request (commits 0c6a45303e2 to a963e831902):

- **Blocking.** A partial item update (the UDP path used while a region has no AIS capability) wiped the item's
  permissions, thumbnail and favorite mark and sent the wiped permissions to the simulator; folders lost their
  thumbnail and favorite the same way. A payer's message or an object name was used as a printf format when payments
  are shown in chat (a remote crash). The external script editor's notecard save dropped embedded items. The new
  `lluuid` test could not link.
- **Regressions of part 1, undone.** The layer validator refusing a sky (above); a name or description line without a
  tab reading as empty; the notecard "Text length" line requiring one space.
- **Inventory.** Long metadata lines stopped an item's import; names and descriptions with a line feed or "\|" broke
  the one-line legacy export; a permissions or sale block without its closing brace kept full permissions (now
  `PERM_NONE`, not for sale); unknown sale types counted as for sale; inventory filter shifts out of range; raw
  pointers in deferred callbacks (ungroup, folder copy, apply to object, friends list, place details); unchecked
  task-inventory casts; task inventory reading stopped at a blank line and local updates dropped a script's engine and
  running state; notecard embedded items were not viewer items, so drag and drop read past them.
- **Parcels, landmarks.** Ownership status from the wire as an unchecked enum; prim capacity overflow; the Options tab
  reset an adult or stage category; access and ban list import miscounted and could leave a resident on both lists;
  ban times used the PC clock; landmark positions summed in float; Copy SLURL for version 1 landmarks.
- **Environment.** `getWaterAtKeyframe` made a second owner (double delete); the day editor's near-keyframe lookup
  deleted far keyframes; Apply to parcel or region did nothing for a day cycle; a loaded frame was edited in a copy
  the day did not hold; keyframes moved without modify permission; editors dereferenced an asset of another type;
  eight sky setters lost edits at relog; `setMieAnisotropy` wrote a temporary; null days, slots and frames.
- **llcommon.** UUID generation shared unprotected state between threads; `operator>>` read uninitialised bytes on a
  short stream; `getNodeID` and `LLXferManager::getNextID` read uninitialised or misaligned bytes.

The environment fixes that change the image, and the design calls, went to the owner on a decision page; part 2
applies the answers.

## Part 2: the owner's decisions (2026-12-05)

Image changes, fixed:

- **One-frame flash at a keyframe.** The end-of-span test used the time in F64 and the blend the same time rounded to
  F32; the rounding could reach the span length, wrap to 0 and show the previous keyframe for a frame. Both now use
  the F64 value, and a zero-length span blends to 0 (`LLSettingsBlenderTimeDelta`).
- **NaN in settings.** A NaN passed every range check. Range-checked reals and vector components now take the range
  minimum (the maximum when only that is bounded, 0 when neither is); a NaN keyframe position goes to 0.
- **Settings that fail validation** are still built and shown (some content that renders today fails validation);
  the eight builders lose their no-op statements and say so in the log.
- **Altitude switch before a track's first keyframe** wraps the position as the day-cycle code does; it blended with
  a negative factor and showed an extrapolated sky.
- **Keyframes at 0 % and 100 %** are the same instant: a keyframe at 100 % now loads as 0 %, so no span has zero length.
  A track that also has its own frame at 0 % keeps that frame and drops the 100 % one with a warning (before, the sky
  jumped from the 100 % frame to the 0 % frame at midnight). A keyframe stored as a whole number is read as a real.
- **Experience overrides.** The shortest transition ending no longer drops the others; clearing a value still
  blending in keeps its key (it faded an empty key and snapped back); cloud coverage fades in the map being built
  (it was overwritten in the same frame and jumped at the end); the end of a fade-out keeps the source value (it erased
  the key, read as zero for one frame). A value cleared before anything of it was shown, or a texture key (neither
  keeps a last value), returns to the source at once: it faded from 0 or towards a null texture.
- **Cloud coverage** in `LLSettingsSky::blend` is blended once, towards the end sky's coverage when the start sky has
  no cloud texture.
- **The sun or moon at azimuth 180 degrees on the horizon** had no rotation axis (`x × −x = 0`) and became a zero
  rotation; a half turn about +Z, the limit of the neighbouring azimuths, is used there.
- **Gamma.** `gammaCorrect` now keeps the result of `componentPow`; the CPU sky colour and the fog follow the sky's
  gamma. In-world check after the change.
- **Classic/tone-mapped switch** during a blend: classic only while both skies are legacy, so the switch happens at the
  legacy keyframe. In-world check after the change.
- **Divisions by zero.** `max_y` and the haze total are floored at 1e-6 in `lllegacyatmospherics.cpp`, `cloudsV.glsl`,
  `skyV.glsl` (which already floored the haze total) and `atmosphericsFuncs.glsl` (the same 0/0 as the other two), and
  in `llcloudshadow.h`; only skies that gave NaN change.
- **Converted Windlight presets** keep today's look (tone-mapped); the reason is written at
  `LLSettingsSky::translateLegacySettings`.
- **Transition time** stays a real number (`DayTransition` took whole seconds: 0.5 s was instant).
- **The Density tab** reads the absorption constant term from its own key and writes one layer beside the ozone layer.
- **Nested density lists**: every layer is checked, also those after a nested list.
- **Rotation overflow**: a non-finite rotation falls back to the identity; a finite one whose length overflows F32 is
  scaled in F64 first.
- **Light exactly on the horizon** is the most attenuated, as just above it.
- **Water's transparent texture** has a validation entry; validation stripped it from every water.
- **A day with no usable sky frame** is refused: the track check counts the frames left after validation, and the day
  builders return nothing when `initialize()` fails, so the caller falls back to the default day.

Design calls, done:

- **Experience pushes** are validated in the partial mode, value by value: a value that fails is dropped with a
  warning and the rest of the push applies; the push is refused only when its common fields fail.
  Haze values a push sends at the top level (the loader reads them there when `legacy_haze` lacks them) are
  checked with the legacy haze ranges, not stripped (`LLSettingsSky::pushValidationList`; Codex review).
- **A failed environment save** calls the editor back with `success` false. After a Save, the editor is unsaved again;
  a failed Save As leaves the flag as it was. The user is told once: by the existing notification (the upload error,
  or "Settings are not supported") or, when none was shown (`results["reported"]` false), by the editor's own. The
  callbacks hold the floater's handle, since a failed upload can answer after the floater closed.
  `LLFloaterFixedEnvironment`'s unused copies of the save callbacks and the day editor's undefined declarations of
  them are removed.
- **Unused llsettingsvo code** removed: the object variant of `updateInventoryItem` (it posted to the agent
  capability), `getSettingsInventory`, `exportFile`, `importFile`, the legacy converters and their compiled-out checks,
  `buildFromOtherSetting`, `combineIntoDayCycle` (null-day crash) with `LLPanelEnvironmentInfo::onPickerAssetDownloaded`,
  `SettingsSaveData` and `isAdvanced`.
- **OpenSim code** is scoped, not removed: `LLPermissions::sIsInOpenSim` and its setter exist only with `OPENSIM`
  (a Second Life build answers `false` at compile time); the suitcase folder type is registered and skipped only with
  `OPENSIM` (the enum value stays so the type numbers do not move); the economy's upload price is read only with
  `OPENSIM`. One visible difference in a Second Life build: LEAP's list of folder type names no longer has "suitcase".
- **UUID dashes** stay unchecked; the reason is written in `LLUUID::validate`.
- **Wrong-typed settings values.** A whole number or text where a real is expected failed the type check and skipped
  the range clamp, yet the loaders read it with `asReal` (text that is not a number reads as 0): an integer fog density
  of -5 reached the renderer. `Validator::verify` now converts such a value with `asReal` and the range check clamps it.
  Values in range are unchanged; only broken content changes. Experience pushes take the same path.
- **Review (auditor, 2026-12-05):** the fixes above for double notifications, the dirty flag after Save As, the
  0 %/100 % collision, the fade-out with nothing to fade from and per-value push checks came from it, with: a saved
  local day that fails to build is not applied as the default day, a refused legacy preset day gives its reason, and
  `convert_time_to_blend_factor` guards a span of zero length. Tests 12 and 13 of `llsettings` and the `max_y = 0`
  case of `llcloudshadow_test` cover the blend timing, the collision and the cloud-fade floor.

Left: the allowed/banned list edits during download need an in-world capture first; experience list moves need one
in-world check; the landmark region retry stays as it is.

## Notes, not fixed

- **OpenSim code (owner, 2026-12-05).** OpenSim code is kept, scoped to OpenSim, never removed. The two upstream
  guards this pass had dropped are back: FS:TJ FIRE-36028 (a full item update keeps the permissions on OpenSim
  grids, now inside the `is_new` branch) and FS:Beq FIRE-30534 (`getSLURLfromPosGlobalAndLocal`, under
  `#ifdef OPENSIM`, used for Copy SLURL only on an OpenSim grid and only for a version 2 landmark, which has a
  local position; Second Life and version 1 landmarks look the region up from the global position, which fixes
  the version 1 SLURL that pointed at the region's corner). `FT_MY_SUITCASE`, the economy's upload price and
  `LLPermissions::sIsInOpenSim` are scoped to OpenSim in part 2.
- **newview, for its pass:** `lloutfitslist.cpp` and `llpanelgroupgeneral.cpp` include `lleconomy.h` without using it.
- **`LLParcel` layout.** clang-analyzer counts 34 padding bytes where 2 would do. Reordering the members is left
  alone: the class is not stored in bulk.
- **`lltimer.h` in `llparcel.h`** may now be unused; other files may rely on it, so it stays until the include pass.
- **A cut item block.** A permissions or sale block without its brace now fails the item's import, which fails a
  notecard; a task inventory file still keeps such an item (with no permissions). The item reader does not check its
  own closing brace.
- **Object and category importers** keep the 255-character line limit; their longest real line is about 134.
- **`LLViewerTextEditor::exportBuffer`** ignores the result of `exportStream`.
- **`read_finite`** falls back to a classic-locale stream where floating-point `std::from_chars` is missing (libc++
  before LLVM 20, for the planned FreeBSD build).
