/**
 * @file lldragdrop32.cpp
 * @brief Handler for Windows specific drag and drop (OS to client) code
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

#if LL_WINDOWS

#if LL_OS_DRAGDROP_ENABLED

#include "linden_common.h"

#include "llwindowwin32.h"
#include "llkeyboardwin32.h"
#include "llwindowcallbacks.h"
#include "lldragdropwin32.h"

class LLDragDropWin32Target:
    public IDropTarget
{
    public:
        ////////////////////////////////////////////////////////////////////////////////
        //
        LLDragDropWin32Target( HWND  hWnd ) :
            mRefCount( 1 ),
            mAppWindowHandle( hWnd ),
            mAllowDrop(false),
            mIsSlurl(false)
        {
        };

        virtual ~LLDragDropWin32Target()
        {
        };

        ////////////////////////////////////////////////////////////////////////////////
        //
        ULONG __stdcall AddRef( void )
        {
            return InterlockedIncrement( &mRefCount );
        };

        ////////////////////////////////////////////////////////////////////////////////
        //
        ULONG __stdcall Release( void )
        {
            LONG count = InterlockedDecrement( &mRefCount );

            if ( count == 0 )
            {
                delete this;
                return 0;
            }
            else
            {
                return count;
            };
        };

        ////////////////////////////////////////////////////////////////////////////////
        //
        HRESULT __stdcall QueryInterface( REFIID iid, void** ppvObject )
        {
            if ( iid == IID_IUnknown || iid == IID_IDropTarget )
            {
                AddRef();
                *ppvObject = this;
                return S_OK;
            }
            else
            {
                *ppvObject = 0;
                return E_NOINTERFACE;
            };
        };

        ////////////////////////////////////////////////////////////////////////////////
        //
        HRESULT __stdcall DragEnter( IDataObject* pDataObject, DWORD grfKeyState, POINTL pt, DWORD* pdwEffect )
        {
            FORMATETC fmtetc = { CF_TEXT, 0, DVASPECT_CONTENT, -1, TYMED_HGLOBAL };

            // support CF_TEXT using a HGLOBAL?
            if ( S_OK == pDataObject->QueryGetData( &fmtetc ) )
            {
                mAllowDrop = true;
                mDropUrl = std::string();
                mIsSlurl = false;

                STGMEDIUM stgmed;
                if( S_OK == pDataObject->GetData( &fmtetc, &stgmed ) )
                {
                    // the text is from another program: it may not be there, and need not end with a NUL
                    PVOID data = GlobalLock( stgmed.hGlobal );
                    if ( data )
                    {
                        mDropUrl = std::string( (const char*)data, strnlen( (const char*)data, GlobalSize( stgmed.hGlobal ) ) );
                    }
                    // XXX MAJOR MAJOR HACK!
                    LLWindowWin32 *window_imp = (LLWindowWin32 *)GetWindowLongPtr( mAppWindowHandle, GWLP_USERDATA );
                    if (NULL != window_imp)
                    {
                        LLCoordGL gl_coord( 0, 0 );

                        POINT pt2;
                        pt2.x = pt.x;
                        pt2.y = pt.y;
                        ScreenToClient( mAppWindowHandle, &pt2 );

                        LLCoordWindow cursor_coord_window( pt2.x, pt2.y );
                        MASK mask = gKeyboard->currentMask(true);

                        LLWindowCallbacks::DragNDropResult result = window_imp->completeDragNDropRequest( cursor_coord_window.convert(), mask,
                            LLWindowCallbacks::DNDA_START_TRACKING, mDropUrl );

                        switch (result)
                        {
                        case LLWindowCallbacks::DND_COPY:
                            *pdwEffect = DROPEFFECT_COPY;
                            break;
                        case LLWindowCallbacks::DND_LINK:
                            *pdwEffect = DROPEFFECT_LINK;
                            break;
                        case LLWindowCallbacks::DND_MOVE:
                            *pdwEffect = DROPEFFECT_MOVE;
                            break;
                        case LLWindowCallbacks::DND_NONE:
                        default:
                            *pdwEffect = DROPEFFECT_NONE;
                            break;
                        }
                    };

                    GlobalUnlock( stgmed.hGlobal );
                    ReleaseStgMedium( &stgmed );
                };
                SetFocus( mAppWindowHandle );
            }
            else
            {
                mAllowDrop = false;
                *pdwEffect = DROPEFFECT_NONE;
            };

            return S_OK;
        };

        ////////////////////////////////////////////////////////////////////////////////
        //
        HRESULT __stdcall DragOver( DWORD grfKeyState, POINTL pt, DWORD* pdwEffect )
        {
            if ( mAllowDrop )
            {
                // XXX MAJOR MAJOR HACK!
                LLWindowWin32 *window_imp = (LLWindowWin32 *)GetWindowLongPtr( mAppWindowHandle, GWLP_USERDATA );
                if (NULL != window_imp)
                {
                    LLCoordGL gl_coord( 0, 0 );

                    POINT pt2;
                    pt2.x = pt.x;
                    pt2.y = pt.y;
                    ScreenToClient( mAppWindowHandle, &pt2 );

                    LLCoordWindow cursor_coord_window( pt2.x, pt2.y );
                    MASK mask = gKeyboard->currentMask(true);

                    LLWindowCallbacks::DragNDropResult result = window_imp->completeDragNDropRequest( cursor_coord_window.convert(), mask,
                        LLWindowCallbacks::DNDA_TRACK, mDropUrl );

                    switch (result)
                    {
                    case LLWindowCallbacks::DND_COPY:
                        *pdwEffect = DROPEFFECT_COPY;
                        break;
                    case LLWindowCallbacks::DND_LINK:
                        *pdwEffect = DROPEFFECT_LINK;
                        break;
                    case LLWindowCallbacks::DND_MOVE:
                        *pdwEffect = DROPEFFECT_MOVE;
                        break;
                    case LLWindowCallbacks::DND_NONE:
                    default:
                        *pdwEffect = DROPEFFECT_NONE;
                        break;
                    }
                };
            }
            else
            {
                *pdwEffect = DROPEFFECT_NONE;
            };

            return S_OK;
        };

        ////////////////////////////////////////////////////////////////////////////////
        //
        HRESULT __stdcall DragLeave( void )
        {
            // XXX MAJOR MAJOR HACK!
            LLWindowWin32 *window_imp = (LLWindowWin32 *)GetWindowLongPtr( mAppWindowHandle, GWLP_USERDATA );
            if (NULL != window_imp)
            {
                LLCoordGL gl_coord( 0, 0 );
                MASK mask = gKeyboard->currentMask(true);
                window_imp->completeDragNDropRequest( gl_coord, mask, LLWindowCallbacks::DNDA_STOP_TRACKING, mDropUrl );
            };
            return S_OK;
        };

        ////////////////////////////////////////////////////////////////////////////////
        //
        HRESULT __stdcall Drop( IDataObject* pDataObject, DWORD grfKeyState, POINTL pt, DWORD* pdwEffect )
        {
            if ( mAllowDrop )
            {
                // window impl stored in Window data (neat!)
                LLWindowWin32 *window_imp = (LLWindowWin32 *)GetWindowLongPtr( mAppWindowHandle, GWLP_USERDATA );
                if ( NULL != window_imp )
                {
                    POINT pt_client;
                    pt_client.x = pt.x;
                    pt_client.y = pt.y;
                    ScreenToClient( mAppWindowHandle, &pt_client );

                    LLCoordWindow cursor_coord_window( pt_client.x, pt_client.y );
                    LLCoordGL gl_coord(cursor_coord_window.convert());
                    LL_INFOS() << "### (Drop) URL is: " << mDropUrl << LL_ENDL;
                    LL_INFOS() << "###        raw coords are: " << pt.x << " x " << pt.y << LL_ENDL;
                    LL_INFOS() << "###      client coords are: " << pt_client.x << " x " << pt_client.y << LL_ENDL;
                    LL_INFOS() << "###         GL coords are: " << gl_coord.mX << " x " << gl_coord.mY << LL_ENDL;
                    LL_INFOS() << LL_ENDL;

                    // no keyboard modifier option yet but we could one day
                    MASK mask = gKeyboard->currentMask( true );

                    // actually do the drop
                    LLWindowCallbacks::DragNDropResult result = window_imp->completeDragNDropRequest( gl_coord, mask,
                        LLWindowCallbacks::DNDA_DROPPED, mDropUrl );

                    switch (result)
                    {
                    case LLWindowCallbacks::DND_COPY:
                        *pdwEffect = DROPEFFECT_COPY;
                        break;
                    case LLWindowCallbacks::DND_LINK:
                        *pdwEffect = DROPEFFECT_LINK;
                        break;
                    case LLWindowCallbacks::DND_MOVE:
                        *pdwEffect = DROPEFFECT_MOVE;
                        break;
                    case LLWindowCallbacks::DND_NONE:
                    default:
                        *pdwEffect = DROPEFFECT_NONE;
                        break;
                    }
                };
            }
            else
            {
                *pdwEffect = DROPEFFECT_NONE;
            };

            return S_OK;
        };

    ////////////////////////////////////////////////////////////////////////////////
    //
    private:
        LONG mRefCount;
        HWND mAppWindowHandle;
        bool mAllowDrop;
        std::string mDropUrl;
        bool mIsSlurl;
        friend class LLWindowWin32;
};

////////////////////////////////////////////////////////////////////////////////
//
LLDragDropWin32::LLDragDropWin32() :
    mDropTarget( NULL ),
    mDropWindowHandle( NULL ),
    mOleInitialized( false )

{
}

////////////////////////////////////////////////////////////////////////////////
//
LLDragDropWin32::~LLDragDropWin32()
{
    teardown();
}

////////////////////////////////////////////////////////////////////////////////
//
bool LLDragDropWin32::init( HWND hWnd )
{
    // The window is re-created for a fullscreen switch or a new size, and init() is called again for the new one:
    // the target of the old window is released first (it was leaked), and OLE is initialised once per init().
    //
    // The new OleInitialize() comes before the old release, so that the thread's OLE count never drops to 0
    // in between (that would uninitialise OLE, and every drop target with it, only to initialise it again).
    // S_FALSE means OLE was already initialised on this thread, which is as good as S_OK; both are
    // paired with an OleUninitialize() in teardown(). The old test (NOERROR != ...) took S_FALSE for a failure
    // and gave up drag and drop for every window after the first.
    if ( FAILED( OleInitialize( NULL ) ) )
    {
        teardown();
        return false;
    }
    releaseTarget();
    if ( mOleInitialized )
    {
        OleUninitialize(); // the count of the previous init(): the one above replaces it
    }
    mOleInitialized = true;

    mDropTarget = new LLDragDropWin32Target( hWnd );

    HRESULT result = CoLockObjectExternal( mDropTarget, TRUE, FALSE );
    if ( S_OK != result )
    {
        // Unable to lock OLE object
        teardown();
        return false;
    }

    result = RegisterDragDrop( hWnd, mDropTarget );
    if ( S_OK != result )
    {
        // RegisterDragDrop failed
        teardown();
        return false;
    }

    // all ok
    mDropWindowHandle = hWnd;
    return true;
}

////////////////////////////////////////////////////////////////////////////////
//
void LLDragDropWin32::reset()
{
    teardown();
}

////////////////////////////////////////////////////////////////////////////////
// Main thread only, like init(): OLE belongs to the thread that initialised it.
void LLDragDropWin32::teardown()
{
    releaseTarget();

    // only what init() initialised (reset() used to call this whether init() had or not)
    if ( mOleInitialized )
    {
        OleUninitialize();
        mOleInitialized = false;
    }
}

////////////////////////////////////////////////////////////////////////////////
//
void LLDragDropWin32::releaseTarget()
{
    if ( mDropTarget )
    {
        if ( mDropWindowHandle )
        {
            RevokeDragDrop( mDropWindowHandle );
            mDropWindowHandle = NULL;
        }
        CoLockObjectExternal( mDropTarget, FALSE, TRUE );
        mDropTarget->Release();
        mDropTarget = NULL;
    }
}

#endif // LL_OS_DRAGDROP_ENABLED

#endif // LL_WINDOWS

