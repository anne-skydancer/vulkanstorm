// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026, Anne Skydancer (Vulkanstorm)
//
// LLExperienceCache callbacks must run on the main coroutine. They build UI (the
// ScriptQuestionExperience notification of process_script_experience_details(),
// floaters, fonts) and so take LLMutex locks, and LLMutex::lock() asserts
// LLCoros::on_main_coro(). The cache answers them from its "ExpCache" HTTP
// coroutines, so it hands those calls to the "mainloop" WorkQueue (the viewer's
// gMainloopWork, pumped by LLAppViewer::idle()). The HTTP side and the coprocedure
// pool are stubbed: the tests call insert() and get() from a coroutine, as
// requestExperiencesCoro(), findExperienceByNameCoro() and
// fetchAssociatedExperienceCoro() do.
//
// The shutdown test must stay the last test: it destroys the cache singleton and
// sShutdown is never reset.

#include "linden_common.h"

#include "../llexperiencecache.h"
#include "../llcoproceduremanager.h"
#include "../llproxy.h"

#include "llcoros.h"
#include "workqueue.h"

#include <memory>

#include "../test/lltut.h"

//=========================================================================
// stubs
LLCoprocedureManager::LLCoprocedureManager()
{
}

LLCoprocedureManager::~LLCoprocedureManager()
{
}

void LLCoprocedureManager::initializePool(const std::string&, size_t)
{
}

LLUUID LLCoprocedureManager::enqueueCoprocedure(const std::string&, const std::string&, CoProcedure_t)
{
    return LLUUID::null;
}

const std::string LLCoreHttpUtil::HttpCoroutineAdapter::HTTP_RESULTS("http_result");
const std::string LLCoreHttpUtil::HttpCoroutineAdapter::HTTP_RESULTS_HEADERS("headers");

LLSD LLCoreHttpUtil::HttpCoroutineAdapter::getAndSuspend(LLCore::HttpRequest::ptr_t, const std::string&,
    LLCore::HttpOptions::ptr_t, LLCore::HttpHeaders::ptr_t)
{
    return LLSD();
}

LLSD LLCoreHttpUtil::HttpCoroutineAdapter::postAndSuspend(LLCore::HttpRequest::ptr_t, const std::string&, const LLSD&,
    LLCore::HttpOptions::ptr_t, LLCore::HttpHeaders::ptr_t)
{
    return LLSD();
}

LLSD LLCoreHttpUtil::HttpCoroutineAdapter::putAndSuspend(LLCore::HttpRequest::ptr_t, const std::string&, const LLSD&,
    LLCore::HttpOptions::ptr_t, LLCore::HttpHeaders::ptr_t)
{
    return LLSD();
}

LLSD LLCoreHttpUtil::HttpCoroutineAdapter::deleteAndSuspend(LLCore::HttpRequest::ptr_t, const std::string&,
    LLCore::HttpOptions::ptr_t, LLCore::HttpHeaders::ptr_t)
{
    return LLSD();
}

LLCore::HttpStatus LLCoreHttpUtil::HttpCoroutineAdapter::getStatusFromLLSD(const LLSD&)
{
    return LLCore::HttpStatus();
}

// llcorehttp supplies HttpRequest and calls back into llmessage for proxy settings.
// The stubbed pool never dispatches a request.
std::string LLProxy::getHTTPProxyForCurl()
{
    return {};
}

void LLProxy::applyProxySettings(CURL*)
{
}

//=========================================================================
namespace tut
{
    struct experiencecache_data
    {
        // stands in for gMainloopWork (llappviewer.cpp)
        std::unique_ptr<LL::WorkQueue> mMainloop = std::make_unique<LL::WorkQueue>("mainloop");

        int mCalls = 0;
        bool mOnMainCoro = false;
        LLSD mSeen;

        experiencecache_data()
        {
            // names the cache file initSingleton() reads, so no viewer cache file is loaded
            LLExperienceCache::setCurrentGrid("experiencecache_test", false);
        }

        LLExperienceCache::ExperienceGetFn_t slot()
        {
            return [this](const LLSD& details)
                {
                    ++mCalls;
                    mOnMainCoro = LLCoros::on_main_coro();
                    mSeen = details;
                };
        }

        static LLSD experience(const LLUUID& id)
        {
            LLSD details;
            details[LLExperienceCache::EXPERIENCE_ID] = id;
            details[LLExperienceCache::NAME] = "Test Experience";
            return details;
        }

        // runs body in a coroutine to its end and returns mCalls as the coroutine saw it
        int callsInCoroutine(const std::function<void()>& body)
        {
            int seen = -1;
            LLCoros::instance().launch("experiencecache_test", [this, &seen, body]()
                {
                    body();
                    seen = mCalls;
                });
            ensure("the coroutine ran to its end", seen >= 0);
            return seen;
        }
    };
    typedef test_group<experiencecache_data> experiencecache_group;
    typedef experiencecache_group::object experiencecache_object;
    tut::experiencecache_group experiencecache("LLExperienceCache");

    // the 2026-12-23 login crash: a get() waiting for the server is answered by
    // processExperience() in the "ExpCache" coroutine
    template<> template<>
    void experiencecache_object::test<1>()
    {
        set_test_name("a waiting get() answered in a coroutine runs on the main coroutine");
        const LLUUID id("8a3b6a0e-6b1f-4d5e-9e3c-1a2b3c4d5e01");

        LLExperienceCache::instance().get(id, slot());
        ensure_equals("not cached: no call yet", mCalls, 0);

        int in_coro = callsInCoroutine([id]() { LLExperienceCache::instance().insert(experiencecache_data::experience(id)); });
        ensure_equals("not called inside the coroutine", in_coro, 0);
        ensure("the cache row is stored at once", LLExperienceCache::instance().get(id).has(LLExperienceCache::NAME));

        mMainloop->runPending();
        ensure_equals("called once on the main loop tick", mCalls, 1);
        ensure("called on the main coroutine", mOnMainCoro);
        ensure_equals("with the experience", mSeen[LLExperienceCache::NAME].asString(), std::string("Test Experience"));

        mMainloop->runPending();
        ensure_equals("and only once", mCalls, 1);
    }

    // fetchAssociatedExperienceCoro() calls get() for an experience already cached
    template<> template<>
    void experiencecache_object::test<2>()
    {
        set_test_name("a cached get() made in a coroutine runs on the main coroutine");
        const LLUUID id("8a3b6a0e-6b1f-4d5e-9e3c-1a2b3c4d5e02");
        LLExperienceCache::instance().insert(experience(id));

        int in_coro = callsInCoroutine([this, id]() { LLExperienceCache::instance().get(id, slot()); });
        ensure_equals("not called inside the coroutine", in_coro, 0);

        mMainloop->runPending();
        ensure_equals("called once on the main loop tick", mCalls, 1);
        ensure("called on the main coroutine", mOnMainCoro);
        ensure_equals("with the experience", mSeen[LLExperienceCache::EXPERIENCE_ID].asUUID(), id);
    }

    // characterisation: callers on the main coroutine keep the immediate call
    template<> template<>
    void experiencecache_object::test<3>()
    {
        set_test_name("on the main coroutine callbacks still run at once");
        const LLUUID id("8a3b6a0e-6b1f-4d5e-9e3c-1a2b3c4d5e03");

        LLExperienceCache::instance().get(id, slot());
        LLExperienceCache::instance().insert(experience(id));
        ensure_equals("waiting get() answered by insert() at once", mCalls, 1);
        ensure("on the main coroutine", mOnMainCoro);

        LLExperienceCache::instance().get(id, slot());
        ensure_equals("cached get() answered at once", mCalls, 2);
        ensure_equals("nothing queued for the main loop", mMainloop->size(), size_t(0));

        LLExperienceCache::instance().insert(experience(id));
        ensure_equals("a callback fires once: a later insert() does not repeat it", mCalls, 2);
    }

    // characterisation: a process without a "mainloop" queue calls back as before
    template<> template<>
    void experiencecache_object::test<4>()
    {
        set_test_name("without a mainloop queue the callback runs where it is answered");
        mMainloop.reset();
        const LLUUID id("8a3b6a0e-6b1f-4d5e-9e3c-1a2b3c4d5e04");

        LLExperienceCache::instance().get(id, slot());
        int in_coro = callsInCoroutine([id]() { LLExperienceCache::instance().insert(experiencecache_data::experience(id)); });
        ensure_equals("called inside the coroutine", in_coro, 1);
    }

    // the signal leaves the map before it fires: callbacks may call get() or erase()
    template<> template<>
    void experiencecache_object::test<5>()
    {
        set_test_name("a callback may call get() and erase() while its signal fires");
        const LLUUID id("8a3b6a0e-6b1f-4d5e-9e3c-1a2b3c4d5e06");

        int inner = 0;
        LLExperienceCache::instance().get(id, [this, id, &inner](const LLSD&)
            {
                ++mCalls;
                // answered from the cache row, once
                LLExperienceCache::instance().get(id, [&inner](const LLSD&) { ++inner; });
                LLExperienceCache::instance().erase(id);
            });
        LLExperienceCache::instance().insert(experience(id));
        ensure_equals("outer callback fired once", mCalls, 1);
        ensure_equals("nested get() answered once", inner, 1);

        // a repeated insert() does not fire the consumed signal again
        LLExperienceCache::instance().insert(experience(id));
        ensure_equals("outer callback not repeated", mCalls, 1);
        ensure_equals("nested callback not repeated", inner, 1);
    }

    // last test: it destroys the cache singleton, which also ends its idleCoro()
    template<> template<>
    void experiencecache_object::test<6>()
    {
        set_test_name("callbacks queued before shutdown are dropped");
        const LLUUID id("8a3b6a0e-6b1f-4d5e-9e3c-1a2b3c4d5e05");

        LLExperienceCache::instance().get(id, slot());
        int in_coro = callsInCoroutine([id]() { LLExperienceCache::instance().insert(experiencecache_data::experience(id)); });
        ensure_equals("not called inside the coroutine", in_coro, 0);

        LLExperienceCache::deleteSingleton();
        mMainloop->runPending();
        ensure_equals("not called after shutdown", mCalls, 0);
    }
} // namespace tut
