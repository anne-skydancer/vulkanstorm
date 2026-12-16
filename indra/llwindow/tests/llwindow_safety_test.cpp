/**
 * @file llwindow_safety_test.cpp
 * @brief Tests for llwindow cleanup, part 1 (see doc/clean/llwindow-findings.md
 *        for the test numbers). Everything here runs without a window system.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * Vulkanstorm Viewer Source Code
 * Copyright (C) 2026, Anne Skydancer
 *
 * This program is free software: you can redistribute it and/or modify it
 * under the terms of the GNU General Public License as published by the
 * Free Software Foundation, version 3 of the License or (at your option)
 * any later version.
 *
 * This program is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See LICENSE and
 * NOTICE.md in the source tree.
 */

#include "linden_common.h"

#include "llkeyboardheadless.h"
#include "llwindowcallbacks.h"
#include "llwindowheadless.h"

#include "../test/lltut.h"

#include <string>
#include <vector>

namespace
{
    // Keeps the characters the window hands to its callbacks.
    class RecordingCallbacks : public LLWindowCallbacks
    {
    public:
        bool handleUnicodeChar(llwchar uni_char, MASK) override
        {
            mChars.push_back(uni_char);
            return true;
        }

        std::vector<llwchar> mChars;
    };

    // A window with no system behind it. The test sets the size it reports and sees what it is asked to resize to.
    class TestWindow : public LLWindowHeadless
    {
    public:
        explicit TestWindow(LLWindowCallbacks* callbacks)
            : LLWindowHeadless(callbacks, "test", "test", 0, 0, 800, 600, 0, false, false, false, false, false)
        {
        }

        using LLWindow::handleUnicodeUTF16;

        bool getSize(LLCoordScreen* size) override
        {
            size->mX = mReportedWidth;
            size->mY = mReportedHeight;
            return true;
        }

        bool setSizeImpl(LLCoordScreen size) override
        {
            ++mResizeCount;
            mLastResize = size;
            return true;
        }

        S32 mReportedWidth = 800;
        S32 mReportedHeight = 600;
        S32 mResizeCount = 0;
        LLCoordScreen mLastResize;
    };

    // gKeyboard is a global the window constructor replaces; the tests put it back.
    struct KeyboardScope
    {
        KeyboardScope() : mSaved(gKeyboard) { gKeyboard = nullptr; }
        ~KeyboardScope() { gKeyboard = mSaved; }
        LLKeyboard* mSaved;
    };
}

namespace tut
{
    struct llwindow_safety_data
    {
    };
    typedef test_group<llwindow_safety_data> llwindow_safety_test_t;
    typedef llwindow_safety_test_t::object llwindow_safety_object_t;
    tut::llwindow_safety_test_t tut_llwindow_safety("llwindow_safety");

    // --- LLKeyboard: names and strings (characterisation of the code before the fixes) ---------

    // Key names, case folded, and single characters.
    template<> template<>
    void llwindow_safety_object_t::test<1>()
    {
        LLKeyboardHeadless keyboard;
        KEY key = 0;
        ensure("Enter", LLKeyboard::keyFromString("Enter", &key));
        ensure_equals("Enter is KEY_RETURN", key, KEY_RETURN);
        ensure("enter in lower case", LLKeyboard::keyFromString("enter", &key));
        ensure_equals("enter is KEY_RETURN", key, KEY_RETURN);
        ensure("F12", LLKeyboard::keyFromString("F12", &key));
        ensure_equals("F12", key, KEY_F12);
        ensure("a", LLKeyboard::keyFromString("a", &key));
        ensure_equals("a becomes A", key, (KEY)'A');
        ensure("7", LLKeyboard::keyFromString("7", &key));
        ensure_equals("7", key, (KEY)'7');
        ensure("slash", LLKeyboard::keyFromString("/", &key));
        ensure_equals("slash", key, (KEY)'/');
    }

    // Strings that are no key fail and leave the output alone.
    template<> template<>
    void llwindow_safety_object_t::test<2>()
    {
        LLKeyboardHeadless keyboard;
        KEY key = 77;
        ensure("empty", !LLKeyboard::keyFromString("", &key));
        ensure("unknown name", !LLKeyboard::keyFromString("NoSuchKey", &key));
        ensure("a space is not a key name", !LLKeyboard::keyFromString(" ", &key));
        ensure_equals("output untouched", key, (KEY)77);
    }

    // The modifier names.
    template<> template<>
    void llwindow_safety_object_t::test<3>()
    {
        MASK mask = 123;
        ensure("NONE", LLKeyboard::maskFromString("NONE", &mask));
        ensure_equals("NONE", mask, (MASK)MASK_NONE);
        ensure("CTL_ALT_SHIFT", LLKeyboard::maskFromString("CTL_ALT_SHIFT", &mask));
        ensure_equals("CTL_ALT_SHIFT", mask, (MASK)(MASK_CONTROL | MASK_ALT | MASK_SHIFT));
        mask = 55;
        ensure("lower case is not a name", !LLKeyboard::maskFromString("shift", &mask));
        ensure_equals("output untouched", mask, (MASK)55);
    }

    // Names of keys, without the translator.
    template<> template<>
    void llwindow_safety_object_t::test<4>()
    {
        LLKeyboardHeadless keyboard;
        ensure_equals("Enter", LLKeyboard::stringFromKey(KEY_RETURN, false), std::string("Enter"));
        ensure_equals("a character with no name is itself", LLKeyboard::stringFromKey('Q', false), std::string("Q"));
        ensure_equals("key 0 is empty", LLKeyboard::stringFromKey(0, false), std::string());
        ensure_equals("a mouse button", LLKeyboard::stringFromMouse(CLICK_MIDDLE, false), std::string("MMB"));
        ensure_equals("no click", LLKeyboard::stringFromMouse(CLICK_NONE, false), std::string());
    }

    // Edges and levels for every key code, and the reset.
    template<> template<>
    void llwindow_safety_object_t::test<5>()
    {
        KeyboardScope scope;
        RecordingCallbacks callbacks;
        LLKeyboardHeadless keyboard;
        keyboard.setCallbacks(&callbacks);
        for (S32 i = 0; i < KEY_COUNT; ++i)
        {
            const KEY key = (KEY)i;
            keyboard.handleTranslatedKeyDown(key, MASK_NONE);
            ensure("down", keyboard.getKeyDown(key));
            keyboard.handleTranslatedKeyDown(key, MASK_NONE);
            ensure("repeat", keyboard.getKeyRepeated(key));
            keyboard.handleTranslatedKeyUp(key, MASK_NONE);
            ensure("up", !keyboard.getKeyDown(key));
        }
        keyboard.handleTranslatedKeyDown(KEY_F1, MASK_NONE);
        keyboard.resetKeys();
        ensure("reset", !keyboard.getKeyDown(KEY_F1));
    }

    // --- LLWindow::handleUnicodeUTF16 ------------------------------------------------------------

    // A surrogate pair is one character; characters outside the pair range pass through.
    template<> template<>
    void llwindow_safety_object_t::test<6>()
    {
        KeyboardScope scope;
        RecordingCallbacks callbacks;
        TestWindow window(&callbacks);
        window.handleUnicodeUTF16(0x0041, MASK_NONE);
        window.handleUnicodeUTF16(0xD83D, MASK_NONE); // high surrogate of U+1F600
        window.handleUnicodeUTF16(0xDE00, MASK_NONE); // low surrogate
        window.handleUnicodeUTF16(0x20AC, MASK_NONE);
        ensure_equals("three characters", callbacks.mChars.size(), (size_t)3);
        ensure_equals("A", callbacks.mChars[0], (llwchar)0x41);
        ensure_equals("the pair", callbacks.mChars[1], (llwchar)0x1F600);
        ensure_equals("euro", callbacks.mChars[2], (llwchar)0x20AC);
    }

    // Unpaired surrogates are kept, as the code says it does, and a pending high surrogate does not leak into the next pair.
    template<> template<>
    void llwindow_safety_object_t::test<7>()
    {
        KeyboardScope scope;
        RecordingCallbacks callbacks;
        TestWindow window(&callbacks);
        window.handleUnicodeUTF16(0xD83D, MASK_NONE); // a high surrogate, then a plain character
        window.handleUnicodeUTF16(0x0042, MASK_NONE);
        window.handleUnicodeUTF16(0xD83D, MASK_NONE); // two high surrogates in a row, then a pair
        window.handleUnicodeUTF16(0xD83D, MASK_NONE);
        window.handleUnicodeUTF16(0xDE00, MASK_NONE);
        window.handleUnicodeUTF16(0xDE00, MASK_NONE); // a low surrogate on its own
        ensure_equals("five characters", callbacks.mChars.size(), (size_t)5);
        ensure_equals("lone high", callbacks.mChars[0], (llwchar)0xD83D);
        ensure_equals("B", callbacks.mChars[1], (llwchar)0x42);
        ensure_equals("first of two highs", callbacks.mChars[2], (llwchar)0xD83D);
        ensure_equals("the pair", callbacks.mChars[3], (llwchar)0x1F600);
        ensure_equals("lone low", callbacks.mChars[4], (llwchar)0xDE00);
    }

    // setMinSize without enforcement only records the limits, and a window that is big enough is left alone.
    template<> template<>
    void llwindow_safety_object_t::test<8>()
    {
        KeyboardScope scope;
        RecordingCallbacks callbacks;
        TestWindow window(&callbacks);
        window.setMinSize(640, 480, false);
        ensure_equals("not enforced", window.mResizeCount, 0);
        window.setMinSize(640, 480, true);
        ensure_equals("800x600 is big enough", window.mResizeCount, 0);
    }
}
