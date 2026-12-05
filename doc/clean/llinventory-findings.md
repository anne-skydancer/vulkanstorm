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
| `llsettingssky.cpp` layer validators | For a layer that is neither a map nor an array, returned the `LLSD` result of `settingValidation` converted to `bool` (always false) after letting it rewrite the array into a map. Two of the three copies printed the errors where they meant the warnings. | One `validateLayers`, which refuses such a layer with a warning and prints the warnings. |
| `llsettingssky.cpp` `get_float` | Left the legacy flag unchanged when the value was in the main map, so a new sky read an uninitialised `bool`. | Clears the flag, as `get_color` does; the scalar members have default values. |
| `llsettingsbase` `replaceSettings(ptr)`, sky and water overrides, sky `blend` | The day-cycle blenders in newview keep null initial and final settings when their track has no frames; an update then replaced the target with a null pointer, dereferenced in the base and again in the overrides. Settings of another type also crashed the overrides, and the sky's `blend` dereferenced a null end in its type assert in RelWithDebInfo. | A null or foreign replacement is refused with a warning and the settings are kept; the sky's `blend` relies on its cast, as the water's does. Test 32. |
| `llsettingsbase` blender `reset`, `triggerComplete` | `reset` used the new initial setting without checking it and warned about the old one; `triggerComplete` checked `mTarget`, then called `mTarget->update()` unchecked. | Both check what they use; `triggerComplete` holds the blender first. |
| `llsettingswater.cpp` `blend` | Checked a `static_pointer_cast` for null, which cannot catch a sky. | `dynamic_pointer_cast`, as the sky does. |
| `llsettingsdaycycle.cpp` `getUpperBoundFrame`, `getLowerBoundFrame` | No range check on the track, and the search's `end()` was dereferenced for an empty track. The only caller asks only while it shows keyframes. | The given position is returned, with a warning. Test 30. |
| `llnotecard.cpp` export | A missing embedded item was counted but not written, so the reader expected one item block more and refused the notecard. The text length was passed to `%d` as a `size_t`. | The count is the number of items written; the length is streamed. Test 27. |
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
| `llinventory.cpp` legacy names and descriptions | An empty value ("name\t\|") fails the last `sscanf` conversion, which left the line's first read, "\|", in the buffer (MSVC C6031: result ignored). Items patched that afterwards; objects and categories did not, so an empty category name came back as " ". | The conversion count is checked and a failed value reads as empty, which also replaces the items' patch. Test 29. |
| `llinventory.cpp` `LLInventoryCategory::importLLSD` | The "favorite" branch was a separate `if` without a return, so it fell through and reported the label as unknown. | Part of the `else if` chain, returning true. Test 29. |
| `llsettingsdaycycle.cpp` `moveTrackKeyframe` | Stored the keyframe at the clamped and at the given position, so a move outside 0..1 left a keyframe outside the day. | Only the clamped one. Test 30. |
| `llsettingsdaycycle.cpp` `defaults` | Built eight frames per track but kept only the last keyframe. Its one caller (the legacy preset import) replaces name, tracks and frames, so nothing showed. | Builds what it describes: one water and one sky frame at 0, once. |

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
- `LLParcel`: 23 server-side functions (sale timer and completion, media reset timer, AABB extension, pass expiry,
  access-entry import and pack, ownership and action strings, overrides, `clearParcel`, `setArea`, `setDiscountRate`,
  `allowTerraformBy`, `isBuyerAuthorized`), the members only they used and the `EAction` enum.
- `LLLandmark::setRegionHandle` and the "local region" shortcut it would have filled, so `mLocalRegion` was never set.
- Settings: `replaceWith`, `replaceWithSky`, `replaceWithWater`; the sky's `getColor`, `getFloat`,
  `getAmbientColorClamped`, `clampColor`, `getHazeColor` (and the haze colour computed on every update for it),
  `mLightDirection`, `sNameToUniformMapping`; the validators `verifyColor`, `verifyVector`, `verifyVectorNormalized`,
  `verifyQuaternion`, `verifyIntegerRange`; the water's empty `getParameterMap` override; `LLSettingsDay`'s and
  `LLSettingsVODay`'s default constructors and `buildDefaultDayCycle`.
- The macros `SETTINGS_OVERRIDE` (always `override`) and `PTR_NAMESPACE` (always `std`).
- Commented-out code in `lluserrelations` and the sky's legacy haze list.

## Fix-it families in part 1

`override` and `= default` / `= delete`, by-value parameters that are moved and `const&` ones, range-based loops with
named bindings, default member initialisers, lambdas for `boost::bind`, braced validation lists instead of
`push_back`, the float `floor`, and `LLSettingsSky`, `LLSettingsWater` and `LLInventoryItem` constructors that name
the class whose method they call (clang-analyzer's VirtualCall: C++ calls that one during construction anyway).

## Tests added

inventorymisc tests 25 to 32, and the new llcommon `lluuid` test, as listed in the tables.

## Analysis

The base run (47458607817): clang-tidy 393, MSVC `/analyze` 11 (nine C6031 ignored `sscanf` results, C6262 and C6340),
ASan + UBSan 2 (the `LLUUID` stores above), TSan none; 172 tests pass under both sanitizers.

The run on this pull request and the baseline it proposes are added when the review round is done.

## For the owner: two sky bugs that change the image

Both are left as they are, because fixing either changes what the sky looks like.

- **The cloud shadow is blended twice.** `LLSettingsSky::blend` first blends `mCloudShadow` in a branch that fades it
  out or in when one side has no cloud texture, and then blends it again, unconditionally, with the other blended
  values. The second blend undoes the fade for the null-texture cases and, for the normal case, moves the value about
  twice as far each step, so a sky transition shows the cloud shadow arriving early. Fixing it means removing the second
  line.
- **The legacy atmospherics never apply gamma.** `LLSettingsSky::gammaCorrect` calls `componentPow(color, gamma)` and
  drops the result (it returns a new colour), so the function returns `saturate(4 × haze)` instead of the
  gamma-corrected colour.
  `lllegacyatmospherics.cpp` uses it for the sky colour outside the low-end path. Fixing it changes that colour.

## Notes, not fixed

- **OpenSim code.** Vulkanstorm is for Second Life only, but llinventory still has OpenSim parts: `FT_MY_SUITCASE`,
  the economy's upload price and `LLPermissions::sIsInOpenSim`. Removing them is the owner's call.
- **newview, for its pass:** `LLSettingsVODay::buildDay` has a statement that does nothing on a validation failure
  (`LLSettingsDay::ptr_t();`), and `lloutfitslist.cpp` and `llpanelgroupgeneral.cpp` include `lleconomy.h` without using
  it.
- **`LLParcel` layout.** clang-analyzer counts 34 padding bytes where 2 would do. Reordering the members is left
  alone: the class is not stored in bulk.
- **`lltimer.h` in `llparcel.h`** may now be unused; other files may rely on it, so it stays until the include pass.
- **`LLSettingsBlender::setBlendFactor`** still runs with null settings when a track has no frames; it is now harmless,
  but the newview blenders could skip such tracks altogether.
