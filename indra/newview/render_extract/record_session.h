// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "record_source.h"
#include "llvolumeobserver.h"
#include <chrono>
#include <string>
#include <string_view>

namespace render_extract::records
{
inline Dirty reason(Event event)
{
    switch (event)
    {
        case Event::move:       return Dirty::placement;
        case Event::look:       return Dirty::look|Dirty::material;
        case Event::material:   return Dirty::material;
        case Event::geometry:   return Dirty::mesh|Dirty::placement|Dirty::look;
        case Event::skin:       return Dirty::skin;
        case Event::parent:     return Dirty::attachment|Dirty::placement|Dirty::skin;
        case Event::visibility: return Dirty::visibility;
        default:                return Dirty::all;
    }
}

class Session
{
    using Clock=std::chrono::steady_clock;
    // Limits are admission guards. No eviction or substitution on overload.
    Journal<Row> journal{262144,262144,8192};
    // Borrow an address only as a reverse-index token. Resolve the exact
    // object lifetime on every use. No owner, reference or queued pointer.
    using Token=std::uintptr_t;
    std::map<Token,std::map<Serial,Id>> dependents;
    std::map<Serial,Token> sources;
    Serial tangentEvents{}, assetEvents{}, generatedEvents{}, sharedEdits{};
    std::map<std::string,Serial> byField;
    int cursor{}, end{}, initial=gObjectList.getNumObjects();
    Serial frames{}, visits{}, sweeps{}, compared{}, inverse{}, waiting{}, faults{}, bootstrapped{};
    Serial written{}, removed{}, unchanged{}, deadlines{}, checkedFaces{}, surfaces{}, loading{}, actors{}, hud{};
    Serial poseCurrent{}, posePending{}, offscreen{}, bounded{}, skinned{}, attached{}, animated{};
    bool failed{};

    void bind(Key key,const LLVolume* mesh)
    {
        const auto token=reinterpret_cast<Token>(mesh);
        auto it=sources.find(key.life);
        if (it!=sources.end())
        {
            if (it->second==token) return;
            auto prior=dependents.find(it->second);
            prior->second.erase(key.life);
            if (prior->second.empty()) dependents.erase(prior);
            sources.erase(it);
        }
        if (mesh)
        {
            dependents[token].emplace(key.life,key.id);
            sources.emplace(key.life,token);
        }
    }

    void fault(Serial life,Difference detail)
    {
        ++faults;
        if (++byField[detail.field]<=3)
            LL_WARNS("Window") << "M5 records mismatch life=" << life << " field=" << detail.field
                << " face=" << detail.face << " frame=" << frames << LL_ENDL;
    }

    void observe(const Row& row,LLVOVolume& object)
    {
        bounded+=row.bounded;
        surfaces+=row.surfaces.size();
        attached+=row.attachment!=0;
        hud+=row.hud;
        actors+=row.actor!=Id{};
        for (const auto& entry:row.looks)
        {
            ++checkedFaces;
            loading+=!entry || entry->pending();
            animated+=entry && entry->animated;
        }
        // View stamps and current palettes are transient. Reading these must
        // never force visibility, skinning, asset requests or a stale pose.
        auto* drawable=object.mDrawable.get();
        if (row.drawable && drawable->getEntry() && !drawable->LLViewerOctreeEntryData::isVisible()) ++offscreen;
        if (row.rigged || row.skin!=Id{})
        {
            ++skinned;
            if (const auto* actor=object.getAvatar(); actor && !actor->isDead() && object.getSkinInfo())
            {
                const auto& cache=actor->mMatrixPaletteCache;
                const auto pose=cache.find(row.skinHash);
                if (pose!=cache.end() && pose->second.mFrame==gFrameCount &&
                    !pose->second.mGLMp.empty() && pose->second.mGLMp.size()==12*pose->second.mMatrixPalette.size())
                {
                    ++poseCurrent;
                    return;
                }
            }
            ++posePending;
        }
    }

    void inspect(LLVOVolume& object,bool atOpen)
    {
        const auto id=look_detail::id(object.getID());
        const auto key=journal.current(id);
        if (!key)
        {
            // Only a display opened over an existing scene can seed rows.
            // A missed birth later fails validation without repairing it.
            if (atOpen && resolve(id)==&object)
            {
                journal.birth(id);
                ++bootstrapped;
            }
            else fault(0,{"birth"});
            return;
        }
        if (resolve(id)!=&object) { fault(key->life,{"identity"}); return; }
        if (journal.pending(*key)) { ++waiting; return; }
        const auto fresh=snapshot(object);
        const auto* stored=journal.find(*key);
        if (!stored) { fault(key->life,{"missing"}); return; }
        const auto diff=difference(*stored,fresh);
        if (diff.field) { fault(key->life,diff); return; }
        ++compared;
        observe(fresh,object);
    }

    void scan()
    {
        const auto until=Clock::now()+std::chrono::microseconds(650);
        // Freeze a high water mark so continual arrivals cannot prevent
        // wrap. Dead-list compaction may move an object behind the cursor.
        // The inverse traversal below also visits rows in stable ID order.
        const int size=gObjectList.getNumObjects();
        if (!end) end=size;
        end=std::min(end,size);
        for (int n=0;n<128 && cursor<end;++n)
        {
            const int index=cursor++;
            ++visits;
            if (auto* object=volume(gObjectList.getObject(index))) inspect(*object,index<initial);
            if (Clock::now()>=until) break;
        }
        if (cursor>=end)
        {
            if (end) ++sweeps;
            cursor=end=initial=0;
        }
        journal.reverse(48,[this](Key key,const Row&){
            if (auto* object=resolve(key.id))
            {
                ++inverse;
                // Compaction cannot hide missing notifications forever.
                // Compare membership here, field values in the forward pass.
                if (look_detail::id(object->getID())!=key.id) fault(key.life,{"identity"});
            }
            else fault(key.life,{"death"});
        });
    }

public:
    Serial completedSweeps() const { return sweeps; }

    void sharedEdit(const LLVolume* mesh,llvolume_observer::Change kind)
    {
        const auto it=dependents.find(reinterpret_cast<Token>(mesh));
        if (it==dependents.end()) return;
        switch (kind)
        {
            case llvolume_observer::Change::tangents: ++tangentEvents; break;
            case llvolume_observer::Change::asset: ++assetEvents; break;
            case llvolume_observer::Change::faces: ++generatedEvents; break;
        }
        for (const auto& [life,id]:it->second)
        {
            if (auto* object=resolve(id); object && object->getVolume()==mesh)
            {
                if (journal.dirty({id,life},Dirty::mesh)) ++sharedEdits;
            }
        }
    }

    void event(LLViewerObject& object,Event event)
    {
        if (object.getPCode()!=LL_PCODE_VOLUME || failed) return;
        const auto& uuid=object.getID();
        if (object.isDead() && event!=Event::death) return;
        if (gObjectList.findObject(uuid)!=&object) return;
        const auto id=look_detail::id(uuid);
        if (event==Event::birth) journal.birth(id);
        else if (auto key=journal.current(id))
        {
            if (event==Event::death)
            {
                bind(*key,nullptr);
                journal.death(*key);
            }
            else journal.dirty(*key,reason(event));
        }
    }

    void step(Serial serial,Serial done)
    {
        if (failed) return;
        ++frames;
        journal.collect(done);
        const auto until=Clock::now()+std::chrono::microseconds(1500);
        const auto batch=journal.admit(serial,512,
            [this](Key key,Dirty)->std::optional<Row> {
                if (auto* object=resolve(key.id))
                {
                    bind(key,object->getVolume());
                    return snapshot(*object);
                }
                bind(key,nullptr);
                fault(key.life,{"absent"});
                return {};
            },[until] { return Clock::now()<until; },sameRow);
        written+=batch.written;
        removed+=batch.removed;
        unchanged+=batch.unchanged;
        deadlines+=batch.deadline;
        if (batch.pressure) fault(0,{"retirement"});
        scan();
        if (frames==1 || frames%300==0) report("progress");
    }

    void fail()
    {
        failed=true;
        listen=nullptr;
        llvolume_observer::notify=nullptr;
        fault(0,{"collector"});
    }

    void report(const char* phase) const
    {
        const auto s=journal.stats();
        LL_INFOS("Window") << "M5 records " << phase << " frames=" << frames
            << " objects=" << s.objects << " live=" << s.live << " births=" << s.births << " deaths=" << s.deaths
            << " bootstrap=" << bootstrapped << " events=" << s.events << " coalesced=" << s.coalesced
            << " written=" << written << " removed=" << removed << " unchanged=" << unchanged
            << " retired=" << s.retired << " pending=" << s.pending << " peak=" << s.peakPending
            << " age=" << s.age << " max_age=" << s.maxAge << " deadlines=" << deadlines
            << " pressure=" << s.pressure << " rejected=" << s.rejected
            << " visited=" << visits << " sweeps=" << sweeps << " matched=" << compared
            << " deferred=" << waiting << " inverse=" << inverse << " faces=" << checkedFaces
            << " surfaces=" << surfaces << " loading=" << loading << " animated=" << animated << " bounded=" << bounded
            << " unseen=" << offscreen << " attached=" << attached << " hud=" << hud
            << " actors=" << actors << " rigged=" << skinned << " poses=" << poseCurrent
            << " meshes=" << dependents.size() << " subscribers=" << sources.size()
            << " tangents=" << tangentEvents << " assets=" << assetEvents
            << " generated=" << generatedEvents << " shared_edits=" << sharedEdits
            << " pose_pending=" << posePending << " faults=" << faults << LL_ENDL;
        if (std::string_view(phase)=="closed")
            for (const auto& [field,count]:byField)
                LL_INFOS("Window") << "M5 record field=" << field << " faults=" << count << LL_ENDL;
    }
};

inline thread_local std::unique_ptr<Session> session;
inline void start() noexcept
{
    try
    {
        session=std::make_unique<Session>();
        llvolume_observer::notify=[](const LLVolume* mesh,llvolume_observer::Change kind) noexcept {
            try { session->sharedEdit(mesh,kind); }
            catch (...) { session->fail(); }
        };
        listen=[](LLViewerObject& object,Event event) noexcept {
            try { session->event(object,event); }
            catch (...) { session->fail(); }
        };
        LL_INFOS("Window") << "M5 records opened" << LL_ENDL;
    }
    catch (...) { LL_WARNS("Window") << "M5 records unavailable" << LL_ENDL; }
}

inline void advance(Serial serial,Serial completed) noexcept
{
    if (!session) return;
    try { session->step(serial,completed); }
    catch (...) { session->fail(); }
}

inline void stop() noexcept
{
    llvolume_observer::notify=nullptr;
    listen=nullptr;
    if (session) session->report("closed");
    session.reset();
}
}
