/**
 * @file llwindowsdl2.h
 * @brief SDL implementation of LLWindow class
 *
 * $LicenseInfo:firstyear=2001&license=viewerlgpl$
 * Second Life Viewer Source Code
 * Copyright (C) 2010, Linden Research, Inc.
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation;
 * version 2.1 of the License only.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301  USA
 *
 * Linden Research, Inc., 945 Battery Street, San Francisco, CA  94111  USA
 * $/LicenseInfo$
 */

#ifndef LL_LLWINDOWSDL2_H
#define LL_LLWINDOWSDL2_H

// Simple Directmedia Layer (http://libsdl.org/) implementation of LLWindow class

#include "llwindow.h"
#include "lltimer.h"

#include "SDL2/SDL.h"
#include "SDL2/SDL_endian.h"

#if LL_X11
// get X11-specific headers for use in low-level stuff like copy-and-paste support
#include "SDL2/SDL_syswm.h"
#endif

// AssertMacros.h does bad things.
#include "fix_macros.h"
#undef verify
#undef require


class LLWindowSDL : public LLWindow
{
public:
    /*virtual*/ void show() override;
    /*virtual*/ void hide() override;
    /*virtual*/ void close() override;
    /*virtual*/ bool getVisible() override;
    /*virtual*/ bool getMinimized() override;
    /*virtual*/ bool getMaximized() override;
    /*virtual*/ bool maximize() override;
    /*virtual*/ void minimize() override;
    /*virtual*/ void restore() override;
    /*virtual*/ bool getFullscreen();
    /*virtual*/ bool getPosition(LLCoordScreen *position) override;
    /*virtual*/ bool getSize(LLCoordScreen *size) override;
    /*virtual*/ bool getSize(LLCoordWindow *size) override;
    /*virtual*/ bool setPosition(LLCoordScreen position) override;
    /*virtual*/ bool setSizeImpl(LLCoordScreen size) override;
    /*virtual*/ bool setSizeImpl(LLCoordWindow size) override;
    /*virtual*/ bool switchContext(bool fullscreen, const LLCoordScreen &size, bool enable_vsync, const LLCoordScreen * const posp = nullptr) override;
    // <FS:Zi> Make shared context work on Linux for multithreaded OpenGL
    void* createSharedContext() override;
    void makeContextCurrent(void* context) override;
    void destroySharedContext(void* context) override;
    /*virtual*/ void toggleVSync(bool enable_vsync) override;
    // </FS:Zi>
    /*virtual*/ bool setCursorPosition(LLCoordWindow position) override;
    /*virtual*/ bool getCursorPosition(LLCoordWindow *position) override;
    /*virtual*/ bool isWrapMouse() const override { return true; }
    /*virtual*/ void showCursor() override;
    /*virtual*/ void hideCursor() override;
    /*virtual*/ void showCursorFromMouseMove() override;
    /*virtual*/ void hideCursorUntilMouseMove() override;
    /*virtual*/ bool isCursorHidden() override;
    /*virtual*/ void updateCursor() override;
    /*virtual*/ void captureMouse() override;
    /*virtual*/ void releaseMouse() override;
    /*virtual*/ void setMouseClipping( bool b ) override;
    /*virtual*/ void setMinSize(U32 min_width, U32 min_height, bool enforce_immediately = true) override;

    /*virtual*/ bool isClipboardTextAvailable() override;
    /*virtual*/ bool pasteTextFromClipboard(LLWString &dst) override;
    /*virtual*/ bool copyTextToClipboard(const LLWString & src) override;

    /*virtual*/ bool isPrimaryTextAvailable() override;
    /*virtual*/ bool pasteTextFromPrimary(LLWString &dst) override;
    /*virtual*/ bool copyTextToPrimary(const LLWString & src) override;

    /*virtual*/ void flashIcon(F32 seconds) override;
    /*virtual*/ F32 getGamma() override;
    /*virtual*/ bool setGamma(const F32 gamma) override; // Set the gamma
    /*virtual*/ U32 getFSAASamples() override;
    /*virtual*/ void setFSAASamples(const U32 samples) override;
    /*virtual*/ bool restoreGamma() override;            // Restore original gamma table (before updating gamma)
    /*virtual*/ ESwapMethod getSwapMethod() override { return mSwapMethod; }
    /*virtual*/ void processMiscNativeEvents() override;
    /*virtual*/ void gatherInput() override;
    /*virtual*/ void swapBuffers() override;
    /*virtual*/ void restoreGLContext() {};

    /*virtual*/ void delayInputProcessing() override { };

    // handy coordinate space conversion routines
    /*virtual*/ bool convertCoords(LLCoordScreen from, LLCoordWindow *to) override;
    /*virtual*/ bool convertCoords(LLCoordWindow from, LLCoordScreen *to) override;
    /*virtual*/ bool convertCoords(LLCoordWindow from, LLCoordGL *to) override;
    /*virtual*/ bool convertCoords(LLCoordGL from, LLCoordWindow *to) override;
    /*virtual*/ bool convertCoords(LLCoordScreen from, LLCoordGL *to) override;
    /*virtual*/ bool convertCoords(LLCoordGL from, LLCoordScreen *to) override;

    /*virtual*/ LLWindowResolution* getSupportedResolutions(S32 &num_resolutions) override;
    /*virtual*/ F32 getNativeAspectRatio() override;
    /*virtual*/ F32 getPixelAspectRatio() override;
    /*virtual*/ void setNativeAspectRatio(F32 ratio) override { mOverrideAspectRatio = ratio; }

    /*virtual*/ void beforeDialog() override;
    /*virtual*/ void afterDialog() override;

    /*virtual*/ bool dialogColorPicker(F32 *r, F32 *g, F32 *b) override;

    /*virtual*/ void *getPlatformWindow() override;
    /*virtual*/ void bringToFront() override;

    /*virtual*/ void allowLanguageTextInput(LLPreeditor* preeditor, bool b) override;
    /*virtual*/ void setLanguageTextInput(const LLCoordGL& pos) override;

    /*virtual*/ void spawnWebBrowser(const std::string& escaped_url, bool async) override;
    /*virtual*/ void openFile(const std::string& file_name) override;

        /*virtual*/ void setTitle(const std::string& title) override;

    void enableIME(bool b);

    static std::vector<std::string> getDynamicFallbackFontList();

    // Not great that these are public, but they have to be accessible
    // by non-class code and it's better than making them global.
#if LL_X11
    Window mSDL_XWindowID;
    Display *mSDL_Display;
#endif
    void (*Lock_Display)() = nullptr;
    void (*Unlock_Display)() = nullptr;

#if LL_GTK
    // Lazily initialize and check the runtime GTK version for goodness.
    static bool ll_try_gtk_init(void);
#endif // LL_GTK

#if LL_X11
    static Window get_SDL_XWindowID();
    static Display* get_SDL_Display();
#endif // LL_X11

protected:
    LLWindowSDL(LLWindowCallbacks* callbacks,
        const std::string& title, int x, int y, int width, int height, U32 flags,
        bool fullscreen, bool clearBg, bool enable_vsync, bool use_gl,
        //bool ignore_pixel_depth, U32 fsaa_samples);
        bool ignore_pixel_depth, U32 fsaa_samples, bool useLegacyCursors); // <FS:LO> Legacy cursor setting from main program
    ~LLWindowSDL() override;

    /*virtual*/ bool    isValid() override;
    /*virtual*/ LLSD    getNativeKeyData() override;

    //void  initCursors();
    void    initCursors(bool useLegacyCursors); // <FS:LO> Legacy cursor setting from main program
    void    quitCursors();
    void    moveWindow(const LLCoordScreen& position,const LLCoordScreen& size);

    // Changes display resolution. Returns true if successful
    bool    setDisplayResolution(S32 width, S32 height, S32 bits, S32 refresh);

    // Go back to last fullscreen display resolution.
    bool    setFullscreenResolution();

    bool    shouldPostQuit() { return mPostQuit; }

protected:
    //
    // Platform specific methods
    //

    // create or re-create the GL context/window.  Called from the constructor and switchContext().
    bool createContext(int x, int y, int width, int height, int bits, bool fullscreen, bool enable_vsync);
    void destroyContext();
    void setupFailure(const std::string& text, const std::string& caption, U32 type);
    void fixWindowSize();
    U32 SDLCheckGrabbyKeys(U32 keysym, bool gain);
    bool SDLReallyCaptureInput(bool capture);

    //
    // Platform specific variables
    //
    U32             mGrabbyKeyFlags;
    int         mReallyCapturedCount;

    SDL_Window* mWindow;
    SDL_Surface* mSurface;
    bool getSurfaceSize(int* width, int* height) const;
    SDL_GLContext mContext;
    SDL_Cursor* mSDLCursors[UI_CURSOR_COUNT];
    LLPreeditor* mPreeditor;
    bool mIMEEnabled;

    std::string mWindowTitle;
    double      mOriginalAspectRatio;
    bool        mNeedsResize;       // Constructor figured out the window is too big, it needs a resize.
    LLCoordScreen   mNeedsResizeSize;
    F32         mOverrideAspectRatio;
    F32     mGamma;
    U32     mFSAASamples;

    int     mSDLFlags;

    int             mHaveInputFocus; /* 0=no, 1=yes, else unknown */
    int             mIsMinimized; /* 0=no, 1=yes, else unknown */

    friend class LLWindowManager;

private:
#if LL_X11
    void x11_set_urgent(bool urgent);
    bool mFlashing;
    LLTimer mFlashTimer;
#endif //LL_X11

    U32 mKeyVirtualKey;
    U32 mKeyModifiers;
    std::string mInputType;

    bool mUseLegacyCursors; // <FS:LO> Legacy cursor setting from main program

public:
#if LL_X11
    static Display* getSDLDisplay();
    LLWString const& getPrimaryText() const { return mPrimaryClipboard; }
    LLWString const& getSecondaryText() const { return mSecondaryClipboard; }
    void clearPrimaryText()  { mPrimaryClipboard.clear(); }
    void clearSecondaryText() { mSecondaryClipboard.clear(); }
private:
    void tryFindFullscreenSize( int &aWidth, int &aHeight );
    void initialiseX11Clipboard();

    bool getSelectionText(Atom selection, LLWString& text);
    bool getSelectionText( Atom selection, Atom type, LLWString &text );

    bool setSelectionText(Atom selection, const LLWString& text);
#endif
    LLWString mPrimaryClipboard;
    LLWString mSecondaryClipboard;
};


class LLSplashScreenSDL : public LLSplashScreen
{
public:
    LLSplashScreenSDL();
    ~LLSplashScreenSDL() override;

    /*virtual*/ void showImpl() override;
    /*virtual*/ void updateImpl(const std::string& mesg) override;
    /*virtual*/ void hideImpl() override;
};

S32 OSMessageBoxSDL(const std::string& text, const std::string& caption, U32 type);

#endif //LL_LLWINDOWSDL_H
