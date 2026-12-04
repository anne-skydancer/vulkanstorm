<!-- SPDX-License-Identifier: GPL-3.0-or-later -->

# llxml: what the cleanup found

Cleanup pass, part 1 (bugs and safety), branch `clean/llxml` on release-clean 98bf518219b, 2026-12-03. Sources: a
read of every file of `indra/llxml`, the analysis run on the base (47219350761) and clang-tidy 22 locally. Every case
is Linden Lab code unless it says otherwise.

As the owner decided on 2026-12-03, these fixes stay on release-clean: they are not hotfixed onto the shipping lines,
and the clean code is tested in world once, when the whole pass is done.

## Crashes and undefined behaviour

| Where | What went wrong | Fix |
|---|---|---|
| `llxmlnode.cpp` `fromXMLRPCValue` | `<int>`, `<i4>`, `<boolean>` and `<double>` were read with `std::stoi` and `std::stod`, which throw on text with no number or one out of range. The text comes from the login and other XML-RPC servers and nothing caught the exception, so a malformed response ended the viewer. | The same parse (`strtol`, `strtod`: leading blanks, a sign, trailing text ignored) refuses such a value, and the response is reported as not parsed. Test 1. |
| `llcontrol.cpp` `typeStringToEnum`, `loadFromFile`, `saveToFile` | An unknown type name in settings.xml (a newer viewer's, or a damaged file) became `(eControlType)-1`; the setting was declared with it and `saveToFile` then read `mTypeString[-1]`. | An unknown name maps to `TYPE_COUNT`, and `loadFromFile` skips the entry with a warning. Unlike an unknown setting of a known type, which CHOP-962 keeps for the newer viewer, such an entry is not kept, so the next save drops it from the file. Every other control gets its type from code. Test 6 of llcontrol. |
| `llxmlnode.cpp` `setName` | The node took its own reference only after removing itself from its parent. When the parent's list held the only reference, the node was freed and `setName` went on writing to it. | The reference is taken first. Test 7. |
| `llxmlnode.h` `CompareAttributes` | The attribute map's order returned true whenever either name was null, so a null name was less than itself. A lookup of a name never added to the string table is a null key, so such lookups broke `std::map`'s strict weak order. | A null name sorts first and equals only itself. Test 8. |
| `llxmlnode.cpp` float readers and writers | The infinities were stored through an `F64` pointer to a `U64`; hex floats were read and written through pointers of another type. | `std::numeric_limits` and `std::bit_cast`, with the same values and text. Test 9. |
| `llxmlnode.cpp` `StartXMLNode` | The version, size and precision attributes were read with `sscanf("%d")` into `U32`s: a number that does not fit is undefined, and "-1" became 4294967295. | A checked reader (`std::from_chars` after the same leading white space and plus sign) refuses both and leaves the value as it was. Test 11. |
| `llxmlnode.cpp` `getIntValue`, `getAttributeS8`, `getAttributeU16`, `getAttributeS16` | -2147483648 was refused, and the negation went through `S32` (overflow for that value). The narrow readers wrapped a value outside their type: 300 read as an `S8` gave 44. | The whole `S32` range is read; the narrow readers refuse a value outside their type and leave the value untouched, as `LLStringUtil::convertToS8` and the others do. Test 5. |
| `llcontrol.cpp` `loadFromFileLegacy` | The version and a rectangle's four numbers were read uninitialised when the attribute was missing or short. | Initialised to 0. |
| `llcontrol.cpp` settings profile (`LL_SETTINGS_PROFILE`) | The counts were keyed with `name.data()` of a `string_view`, which is not terminated, so a name read on to the next NUL. | Keyed with a `std::string`. |
| `llxmlnode.cpp` `parseBuffer` | Every node kept the address of the expat parser, a local of `parseBuffer`, after the parse. | `EndXMLNode` clears it. |
| `LLXmlParser`, `LLXmlTree`, `LLXmlTreeNode` | Each owns what its destructor frees and could be copied: a copy would free it twice. Nothing copied them. | Copies deleted. |

## Wrong results

| Where | What went wrong | Fix |
|---|---|---|
| `llxmlnode.cpp` `escapeXML` (Firestorm) | The check that replaces control characters compared with decimal 20 instead of 0x20, so 0x14 to 0x1F were written as they were. XML 1.0 forbids them, so a file written with one (a saved floater or panel layout, for instance) could not be read back. | Replaced like the others; tab, line feed and carriage return pass. Test 2. |
| `llxmlparser.cpp` `endCdataSectionHandler` | The end of a CDATA section added one to the nesting depth instead of taking one off, so a file with CDATA tripped the depth assertion at the end of `parseFile`. | Takes one off. Test 3. |
| `llxmltree.cpp` `getTextContents` | Removed the escapes of quoted text from the node's own contents, so a second call lost one more level of them. | Works on a copy, as `LLXMLNode::getTextContents` does. Test 4. |
| `llxmlnode.h` one-value `setFloatValue`, `setDoubleValue` | Dropped their precision argument. Every caller passes none, so nothing they write changes. | Passed on. Test 6. |
| `llcontrol.cpp` settings profile | The rows were gathered in a global vector that was never emptied, so a second write repeated the first one's rows. | A local vector per write. |

## Cost

- `XMLData`, expat's text handler for `LLXMLNode`, copied the node's whole value, appended the new piece and stored it
  back, for each piece. expat delivers text in many pieces (around every entity and line), so reading a long text was
  quadratic. It appends in place through `LLXMLNode::appendValue`. Test 10.
- `LLXmlTreeNode` kept each attribute value in its own heap string, deleted by hand; the map holds the strings.
  `LLXmlTreeParser::characterData` built the text even when the contents are not kept.
- `getBoolValue` allocated its strings with `new[]` and `delete[]`; it uses a vector.
- The settings profile wrote each row through its own `ostringstream`; the rows go into one string.
- Strings the constructors store are taken by value and moved, the `LLSD` defaults are read through `const&`, and
  `getLayeredXMLNode` reads its file names in place.

## Removed code

No caller by name anywhere in indra, tests included:

- `LLXMLNode`: `createUnitTest` and `performUnitTest` with `get_rand` and `get_rand_node`, `parseStream` (which also
  leaked the expat parser when a parse failed), `scrubToTree`, `getDescendants`, `findID`, `getNodeRefValue` and
  `setNodeRefValue`. A "noderef" type attribute in a file is still read and written.
- `LLXmlTree::dump`, `dumpNode`, `LLXmlTreeNode::dump` and `test_llxmltree`, their only caller.
- `LLXmlTreeParser::mDump`, never set, so its logging, `tabs()` and six handlers that only logged never ran.
- The commented-out test program at the end of `llxmlparser.cpp`, and llcontrol's `TEST_HARNESS` and
  `TEST_CACHED_CONTROL` blocks (neither macro is defined anywhere).

## Fix-it families in part 1

`override` and `= default`, by-value and `const&` parameters, range-based loops with named bindings, default member
initialisers (with `LLControlCache::mType`, which had none, set once instead of twice), a lambda for `std::bind`, and
the `char` overload of `find` for single quotes.

## Tests added

`indra/llxml/tests/llxmlnode_test.cpp` (new, 11 tests) and test 6 of `llcontrol_test.cpp`, as listed in the tables.

## Analysis

The analysis run on this pull request (47224749440) is clean apart from clang-tidy's style findings: the sanitizers
(with the new llxmlnode test, 11 of 11, and llcontrol, 6 of 6, under ASan and TSan) and MSVC /analyze find nothing.
Its 139 clang-tidy findings are the baseline (`.github/analysis/baseline/llxml.json`), all left for part 2 (style):
`use-nullptr` 83, `use-auto` 35, `use-using` 14, `use-bool-literals` 6, `return-braced-init-list` 1.

clang-tidy 22 has checks the CI runner's version lacks. On llxml it reports 47 C-style casts, five static initialisers
that may throw (the profile's globals, the type-name tables and the tree's attribute-name table; they allocate at start
up) and one destructor that may let an exception escape (`~LLControlGroup` calls the profile's `cleanup`). They are not
in the baseline.

## Part 2: style

The 139 clang-tidy findings left in the baseline after part 1, rewritten one family per commit. The commits whose
subject ends in "(style)" change only how the code is written, and the analysis compares their compiled code before and
after; the two untagged code commits are read line by line.

| Family | Count | How |
|---|---|---|
| `modernize-use-nullptr` | 83 | `NULL` and two literal `0` pointer returns become `nullptr`, and one `NULL` in an `llassert`, which clang-tidy skips. |
| `modernize-use-auto` | 29 | Iterators from `find` and `beginMap`, `new` expressions and the casts of expat's `userData`. |
| `modernize-use-using` | 14 | The `typedef`s become `using`. Not style for the two control enums: `typedef enum e_control_type { ... } eControlType;` and its sanity twin become `enum eControlType { ... };` (the `e_` tags had no other use), in their own commit, because a function's link name includes its enum's tag. The machine code is the same. |
| `modernize-use-bool-literals` | 6 | `while (1)` becomes `while (true)`, and a `0` passed as a `bool` becomes `false`. |
| `modernize-return-braced-init-list` | 1 | `convert_from_llsd<LLQuaternion>` returns `{}` for a bad value. |
| `modernize-use-auto` on hand-written loops | 6 | Not style: the six loops whose end iterator was flagged walk their maps with range-for. clang-tidy 22, used for part 1's `loop-convert`, does not flag them, so part 1 missed them. The five loops over the children and attribute maps no longer copy each child's pointer, which saves one reference increment and decrement per child; `findDefault`'s loop held a raw pointer and stays the same. |

The comment above `eControlType` now says that `mTypeString` is defined in `llcontrol.cpp`.

## Notes, not fixed

- **`LLControlCache` is shared by name.** Its instance tracker is keyed by the setting's name only, so an
  `LLCachedControl` for a name that exists in two control groups binds to whichever group made the cache first.
- **`LLCachedControl` across threads.** A cached control read on a worker thread while the main thread changes the
  setting reads a value being written. This belongs to the newview pass, where the worker-thread readers are.
- **Global state, main thread only:** `LLXMLNode::sStripEscapedStrings` is switched off and on around each XML-RPC
  parse by `llxmlrpctransaction.cpp`, and `LLXmlTree::sAttributeKeys` is one string table for every tree. Both are
  safe only while every parse runs on the main thread, as today.
- **`LL_ERRS` on bad files in development builds.** `parseBuffer` (and `CONTROL_ERRS` in llcontrol) stop a
  RelWithDebInfo or Debug viewer on a parse failure; Release only warns.
- **`getBoolValue`** loses its place after an invalid token, so the values after it are read misaligned.
- **`parseInteger`, `parseFloat`** wrap their integer part on overflow instead of refusing it.
- **Settings profile.** Each control group's `cleanup` writes the same file, so the last group's counts win.
- **newview's `TEST_CACHED_CONTROL` block** waits for the newview pass.
