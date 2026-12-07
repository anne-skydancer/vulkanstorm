# -*- cmake -*-

project(llaudio)

include(00-Common)
include(LLAudio)
include(FMODSTUDIO)
include(OPENAL)
include(SOLOUD)
include(LLCommon)
include(LLWindow)

set(llaudio_SOURCE_FILES
    llaudioengine.cpp
    lllistener.cpp
    llaudiodecodemgr.cpp
    llvorbisencode.cpp
    )

set(llaudio_HEADER_FILES
    CMakeLists.txt

    llaudioengine.h
    lllistener.h
    llaudiodecodemgr.h
    llvorbisencode.h
    llwindgen.h
    )

if (TARGET ll::fmodstudio)
    list(APPEND llaudio_SOURCE_FILES
         llaudioengine_fmodstudio.cpp
         lllistener_fmodstudio.cpp
         llstreamingaudio_fmodstudio.cpp
         )

    list(APPEND llaudio_HEADER_FILES
         llaudioengine_fmodstudio.h
         lllistener_fmodstudio.h
         llstreamingaudio_fmodstudio.h
         )
endif ()

if (TARGET ll::openal)
  list(APPEND llaudio_SOURCE_FILES
    llaudioengine_openal.cpp
    lllistener_openal.cpp
    )
  
  list(APPEND llaudio_HEADER_FILES
    llaudioengine_openal.h
    lllistener_openal.h
    )
endif ()

if (TARGET ll::soloud)
    list(APPEND llaudio_SOURCE_FILES
         llaudioengine_soloud.cpp
         lllistener_soloud.cpp
         llmusicdecoder.cpp
         llmusicparse.cpp
         llmusicpipeline.cpp
         llmusicsession.cpp
         llmusicvoice.cpp
         llstreamingaudio_soloud.cpp
         )
    list(APPEND llaudio_HEADER_FILES
         llaudioengine_soloud.h
         lllistener_soloud.h
         llmusicdecoder.h
         llmusicparse.h
         llmusicpipeline.h
         llmusicring.h
         llmusicsession.h
         llmusicvoice.h
         llstreamingaudio_soloud.h
         )
endif ()

list(APPEND llaudio_SOURCE_FILES ${llaudio_HEADER_FILES})

add_library (llaudio ${llaudio_SOURCE_FILES})
target_include_directories( llaudio  INTERFACE   ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries( llaudio
        llcommon
        llmath
        llmessage
        llfilesystem
        ll::vorbis
    )

if( TARGET ll::openal )
    target_link_libraries( llaudio ll::openal )
endif()
if( TARGET ll::fmodstudio )
    target_link_libraries( llaudio ll::fmodstudio )
endif()
if( TARGET ll::soloud )
    target_link_libraries( llaudio ll::soloud )
endif()

# tests
if (LL_TESTS AND TARGET ll::soloud)
    include(LLAddBuildTest)
    # Headless: SoLoud's null backend, no sound device
    LL_ADD_INTEGRATION_TEST(llsoloud_adapter "" "llaudio;llcommon")
    # The parcel music player (doc/soloud_audio.md): the ring (two threads), the parsers, the decoders and the
    # pipeline from memory (no network), the voice's envelope and fades
    LL_ADD_INTEGRATION_TEST(llmusic_ring "" "llaudio;llcommon")
    LL_ADD_INTEGRATION_TEST(llmusic_parse "" "llaudio;llcommon")
    LL_ADD_INTEGRATION_TEST(llmusic_pipeline "" "llaudio;llcommon")
    LL_ADD_INTEGRATION_TEST(llmusic_voice "" "llaudio;llcommon")
    # The session against a loopback server on 127.0.0.1 (stall, 404, 503, playlist to an ICY stream)
    LL_ADD_INTEGRATION_TEST(llmusic_session "" "llaudio;llcommon")
endif ()
