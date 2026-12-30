/**
 * @file llappviewerlinux.h
 * @brief The LLAppViewerLinux class declaration
 *
 * $LicenseInfo:firstyear=2007&license=viewerlgpl$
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

#ifndef LL_LLAPPVIEWERLINUX_H
#define LL_LLAPPVIEWERLINUX_H

#ifndef LL_LLAPPVIEWER_H
#include "llappviewer.h"
#endif

#include "lllinuxzink.h"

class LLCommandLineParser;

class LLAppViewerLinux : public LLAppViewer
{
public:
    LLAppViewerLinux();
    virtual ~LLAppViewerLinux();

    //
    // Main application logic
    //
    virtual bool init() override;            // Override to do application initialization
    std::string generateSerialNumber() override;
    bool setupSLURLHandler();

protected:
    void selectGLBackend() override;
    bool initWindow() override;
    LLLinuxZink::Environment mZinkEnvironment;

    virtual bool beingDebugged() override;

    virtual bool restoreErrorTrap() override;
    virtual void initCrashReporting(bool reportFreeze);

    virtual void initLoggingAndGetLastDuration() override;
    virtual bool initParseCommandLine(LLCommandLineParser& clp) override;

    virtual bool initSLURLHandler() override;
    virtual bool sendURLToOtherInstance(const std::string& url) override;
};

#endif // LL_LLAPPVIEWERLINUX_H
