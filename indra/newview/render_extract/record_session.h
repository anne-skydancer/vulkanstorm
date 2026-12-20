// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "record_frame.h"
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
        case Event::geometry:   return Dirty::mesh|Dirty::placement|Dirty::look|Dirty::skin;
        case Event::skin:       return Dirty::skin;
        case Event::parent:     return Dirty::attachment|Dirty::placement|Dirty::skin|Dirty::look;
        case Event::visibility: return Dirty::visibility;
        case Event::faces:      return Dirty::placement|Dirty::look;
        case Event::faceMedia:
        case Event::parcelMedia:
        case Event::diffuseMedia:
        case Event::mediaFlags: return Dirty::look;
        default:                return Dirty::all;
    }
}

class Session
{
    using Clock=std::chrono::steady_clock;
    // Limits are admission guards. No eviction or substitution on overload.
    Journal<Row> journal{262144,262144,8192};
    FrameInputs current{journal};
    // Borrow an address only as a reverse-index token. Resolve the exact
    // object lifetime on every use. No owner, reference or queued pointer.
    using Token=std::uintptr_t;
    std::map<Token,std::map<Serial,Id>> dependents;
    std::map<Serial,Token> sources;
    // Index published bases by logical asset and object lifetime. A face
    // with an override still observes the shared base in its record.
    std::map<Id,std::map<Serial,Id>> baseUsers;
    std::map<Serial,std::vector<Id>> bases;
    std::vector<Id> baseScratch;
    Serial baseSubscribers{};
    Serial tangentEvents{}, assetEvents{}, generatedEvents{}, sharedEdits{};
    Serial faceMedia{}, parcelMedia{}, diffuseMedia{}, mediaFlags{};
    std::map<std::string,Serial> byField;
    int cursor{}, end{}, initial=gObjectList.getNumObjects();
    Serial frames{}, visits{}, sweeps{}, compared{}, inverse{}, waiting{}, faults{}, bootstrapped{};
    Serial written{}, removed{}, unchanged{}, deadlines{}, checkedFaces{}, surfaces{}, loading{}, actors{}, hud{};
    Serial poseCurrent{}, posePending{}, offscreen{}, bounded{}, skinned{}, attached{}, animated{};
    bool failed{};

    struct Reads
    {
        Serial count{}, bytes{}, ns{};
        void add(Clock::time_point start,std::size_t size)
        {
            ns+=std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now()-start).count();
            ++count;
            bytes+=size;
        }
    };
    Reads places, layouts, materials, skins;

    Row refresh(Key key,Dirty mask,LLVOVolume& object)
    {
        // find is intentionally allowed only here for reusing clean
        // components of the same lifetime. Never return it to a draw.
        const auto* old=journal.find(key);
        const auto* mesh=object.getVolume();
        const auto token=reinterpret_cast<Token>(mesh);
        const auto prior=sources.find(key.life);
        if (!old || token!=(prior==sources.end() ? 0 : prior->second))
        {
            mask=Dirty::all;
            bind(key,mesh);
        }
        Row row=old ? *old : Row{};
        const auto needs=[&](Dirty bits){return (mask&bits)!=Dirty::none;};
        auto* drawable=object.mDrawable.get();
        if (drawable && drawable->isDead()) drawable=nullptr;
        if (row.drawable!=bool(drawable) || (drawable && row.drawableFaces!=drawable->getNumFaces()))
            mask|=Dirty::placement|Dirty::look;
        if (row.requested!=object.getLOD()) mask|=Dirty::placement|Dirty::mesh;

        if (needs(Dirty::placement|Dirty::visibility|Dirty::attachment))
        {
            const auto start=Clock::now();
            static_cast<Placement&>(row)=placement(object);
            places.add(start,sizeof(Placement));
            if (old && (old->rigged!=row.rigged || old->actor!=row.actor ||
                old->active!=row.active || old->built!=row.built || old->parent!=row.parent))
                mask|=Dirty::skin|Dirty::look;
        }
        if (needs(Dirty::mesh))
        {
            const auto start=Clock::now();
            row.geometry=geometry(object);
            layouts.add(start,sizeof(Mesh)+row.geometry->surfaces.size()*sizeof(Surface));
            if (old && old->geometry->surfaces.size()!=row.geometry->surfaces.size()) mask|=Dirty::look;
        }
        if (needs(Dirty::skin))
        {
            const auto start=Clock::now();
            static_cast<Skin&>(row)=binding(object);
            skins.add(start,sizeof(Skin));
        }
        if (needs(Dirty::look|Dirty::material) || row.appearance->transient ||
            row.appearance->looks.size()!=object.getNumTEs())
        {
            const auto start=Clock::now();
            row.appearance=appearance(object,row);
            bindBases(key,row.appearance.get());
            materials.add(start,sizeof(Appearance)+row.appearance->looks.size()*sizeof(std::optional<Look>));
        }
        return row;
    }

    void bindBases(Key key,const Appearance* next)
    {
        // Admission can defer after a read. Track actual subscriptions
        // separately so even an unpublished lifetime can detach on death.
        baseScratch.clear();
        if (next)
            for (const auto& entry:next->looks)
                if (entry && entry->base && entry->gltfID!=Id{}) baseScratch.push_back(entry->gltfID);
        auto old=bases.find(key.life);
        if (old!=bases.end())
        {
            if (old->second==baseScratch) return;
            for (const auto& asset:old->second)
            {
                auto users=baseUsers.find(asset);
                if (users==baseUsers.end()) continue;
                baseSubscribers-=users->second.erase(key.life);
                if (users->second.empty()) baseUsers.erase(users);
            }
            if (baseScratch.empty()) bases.erase(old);
        }
        if (baseScratch.empty()) return;
        bases[key.life]=baseScratch;
        for (const auto& asset:baseScratch)
            baseSubscribers+=baseUsers[asset].emplace(key.life,key.id).second;
    }

    void unbind(Key key)
    {
        bindBases(key,nullptr);
        bind(key,nullptr);
    }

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
        surfaces+=row.geometry->surfaces.size();
        attached+=row.attachment!=0;
        hud+=row.hud;
        actors+=row.actor!=Id{};
        for (const auto& entry:row.appearance->looks)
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
    FrameInputs* sunFrame() { return failed ? nullptr : &current; }

    // Login fixture drives the same demand reader while a change is
    // waiting in the FIFO. Neither lookup may drain or repair the row.
    bool pendingMove(Serial display,LLVOVolume& object)
    {
        current.begin(display);
        const auto key=journal.current(look_detail::id(object.getID()));
        const auto* old=key ? journal.find(*key) : nullptr;
        const auto* unit=current.request(object);
        return old && journal.pending(*key) && !journal.ready(*key) && unit &&
            !unit->gate.accepts(display,gFrameCount) && unit->members.size()==1 &&
            unit->members[0].key==*key && unit->members[0].where.position!=old->position &&
            !placementDifference(unit->members[0].where,placement(object)).field &&
            current.request(object)==unit;
    }

    bool publicationProbe(Serial display,LLVOVolume& object)
    {
        current.begin(display);
        const auto* unit=current.request(object);
        const bool candidate=unit && unit->gate.accepts(display,gFrameCount) &&
            !unit->gate.accepts(display+1,gFrameCount) &&
            unit->transforms.size()==1 && unit->transforms.front().size()==1;
        current.finish(display);
        current.begin(++display);
        current.request(object);
        note(&object,Event::move);
        current.finish(display);
        return candidate && current.accepted==1 && current.changed==1;
    }

    void beforeCull(Serial display)
    {
        if (!failed) current.beforeCull(display);
    }

    void finish(Serial display)
    {
        if (!failed) current.finish(display);
    }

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

    void resolved(LLViewerObject& writer,U8 slot)
    {
        event(writer,Event::material);
        const auto* face=writer.getTE(slot);
        if (!face || !face->isGLTFRenderMaterialReady()) return;
        const auto* base=face->getGLTFMaterial();
        if (!base || face->getGLTFRenderMaterial()!=base) return; // private render copy
        const auto users=baseUsers.find(look_detail::id(writer.getRenderMaterialID(slot)));
        if (users==baseUsers.end()) return;
        for (const auto& [life,id]:users->second)
        {
            const auto key=journal.current(id);
            if (!key || key->life!=life) continue;
            auto* object=resolve(id);
            if (!object || object==&writer) continue;
            // A queued reassignment or a local reload can change the
            // actual base before its published membership is updated.
            for (int i=0;i<object->getNumTEs();++i)
                if (const auto* te=object->getTE(U8(i)); te && te->getGLTFMaterial()==base)
                {
                    journal.dirty(*key,Dirty::material);
                    break;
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
                unbind(*key);
                journal.death(*key);
            }
            else if (journal.dirty(*key,reason(event)))
            {
                faceMedia+=event==Event::faceMedia;
                parcelMedia+=event==Event::parcelMedia;
                diffuseMedia+=event==Event::diffuseMedia;
                mediaFlags+=event==Event::mediaFlags;
            }
        }
    }

    void step(Serial serial,Serial done)
    {
        if (failed) return;
        ++frames;
        journal.collect(done);
        const auto until=Clock::now()+std::chrono::microseconds(1500);
        const auto batch=journal.admit(serial,512,
            [this](Key key,Dirty mask)->std::optional<Row> {
                if (auto* object=resolve(key.id))
                {
                    return refresh(key,mask,*object);
                }
                unbind(key);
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
        bindingChanged=nullptr;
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
            << " base_assets=" << baseUsers.size() << " base_subscribers=" << baseSubscribers
            << " tangents=" << tangentEvents << " assets=" << assetEvents
            << " generated=" << generatedEvents << " shared_edits=" << sharedEdits
            << " media_face=" << faceMedia << " media_parcel=" << parcelMedia
            << " media_diffuse=" << diffuseMedia << " media_flags=" << mediaFlags
            << " place_reads=" << places.count << " place_bytes=" << places.bytes << " place_ns=" << places.ns
            << " mesh_reads=" << layouts.count << " mesh_bytes=" << layouts.bytes << " mesh_ns=" << layouts.ns
            << " look_reads=" << materials.count << " look_bytes=" << materials.bytes << " look_ns=" << materials.ns
            << " skin_reads=" << skins.count << " skin_bytes=" << skins.bytes << " skin_ns=" << skins.ns
            << " pre_cull=" << current.frames << " units=" << current.requested << " members=" << current.members
            << " ready_units=" << current.accepted << " actor_units=" << current.actorUnits
            << " fallback_units=" << current.unavailable << " changed_units=" << current.changed
            << " hot_pending=" << current.pending << " hot_rigged=" << current.rigged
            << " hot_posed=" << current.posed << " hot_unseen=" << current.unseen
            << " hot_unindexed=" << current.unindexed << " hot_limits=" << current.limits
            << " hot_ns=" << current.ns << " hot_max_phase_ns=" << current.maxNs
            << current.poseCounts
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
        bindingChanged=[](LLViewerObject& object,U8 slot) noexcept {
            try { session->resolved(object,slot); }
            catch (...) { session->fail(); }
        };
        LL_INFOS("Window") << "M5 records opened current=1" << LL_ENDL;
    }
    catch (...) { LL_WARNS("Window") << "M5 records unavailable" << LL_ENDL; }
}

inline void advance(Serial serial,Serial completed,Serial display=0) noexcept
{
    if (!session) return;
    try
    {
        session->finish(display);
        session->step(serial,completed);
    }
    catch (...) { session->fail(); }
}

inline void stop() noexcept
{
    llvolume_observer::notify=nullptr;
    listen=nullptr;
    bindingChanged=nullptr;
    if (session) session->report("closed");
    session.reset();
}
}
