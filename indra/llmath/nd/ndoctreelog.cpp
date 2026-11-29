/**
 * $LicenseInfo:firstyear=2014&license=fsviewerlgpl$
 * Phoenix Firestorm Viewer Source Code
 * Copyright (C) 2014, Nicky Dasmijn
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
 * The Phoenix Firestorm Project, Inc., 1831 Oakwood Drive, Fairmont, Minnesota 56031-3225 USA
 * http://www.firestormviewer.org
 * $/LicenseInfo$
 */

#include "llpreprocessor.h"
#include "llmath.h"
#include "nd/ndoctreelog.h"
#include "llfile.h"

#include <iomanip>
#include <memory>
#include <mutex>

namespace nd
{
    namespace octree
    {
        namespace debug
        {
            U32 gOctreeDebug;

            namespace
            {
                // Octree insert/remove can log from several threads: one lock covers creating the stream and every
                // write. The stream is created once; a failed open is kept (and not retried on every call).
                std::mutex sLogMutex;
                std::unique_ptr<llofstream> sLogStream;
                bool sLogTried = false;
                std::string sOctreeLogFilename;
            }

            void setOctreeLogFilename( std::string const &aFilename )
            {
                std::lock_guard<std::mutex> lock(sLogMutex);
                sOctreeLogFilename = aFilename;
            }

            void doOctreeLog( std::string const &aStr )
            {
                std::lock_guard<std::mutex> lock(sLogMutex);
                if( sLogStream && sLogStream->is_open() )
                {
                    *sLogStream << aStr;
                    sLogStream->flush();
                }
            }

            void checkOctreeLog()
            {
                std::lock_guard<std::mutex> lock(sLogMutex);
                if( sLogTried || sOctreeLogFilename.empty() )
                {
                    return;
                }
                sLogTried = true;

                sLogStream = std::make_unique<llofstream>();
                sLogStream->open( sOctreeLogFilename.c_str(), std::ios::out );
                if( sLogStream->is_open() )
                {
                    time_t curTime;
                    time(&curTime);
                    tm curTimeUTC {};
#if LL_WINDOWS
                    gmtime_s( &curTimeUTC, &curTime );
#else
                    gmtime_r( &curTime, &curTimeUTC );
#endif

                    // put_time writes what asctime did (which ends its text with a newline); gmtime_s/gmtime_r keep the
                    // broken-down time out of a shared static buffer
                    *sLogStream << "Starting octree log" << std::put_time( &curTimeUTC, "%a %b %e %H:%M:%S %Y" ) << '\n' << std::endl; // NOLINT(performance-avoid-endl): the log is read while the viewer runs
                    sLogStream->flush();
                }
            }
        }
    }
}

