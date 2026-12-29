// SPDX-License-Identifier: GPL-3.0-or-later
// Included only by outfit_delivery.cpp. Replay viewer-thread callbacks at the
// decoded name/value boundary. No socket, renderer, inventory server or retries.
// Treatments are individual interventions on the SAME planner and manager.
// No intervention edits a timer or clears a gate. Simulated retirements and
// inventory service completions are separate from the ordering matrix.
using Event = LLSelfAttachmentTrace::Event;

void plan_outfit()
{
    LLInventoryModel::item_array_t selected;
    for (auto id : gInventory.cof)
        selected.push_back(gInventory.getItem(100 + id.n)); // COF link -> base ID
    LLAppearanceMgr::instance().version = 1;
    LLAppearanceMgr::instance().plan(selected);
}

bool expired(int id)
{
    return warnings.str().find("ATT expiring request for attachment " + std::to_string(id)
                               + " item_id " + std::to_string(id) + " after ") != std::string::npos;
}

LLViewerObject& root_for(Scene& scene, int identity, int point = 1)
{
    avatar.mAttachmentPoints[point] = &scene.joints[point];
    auto& obj = scene.objects.emplace_back(0, 2, LLTimer::now, nullptr, 1000 + identity);
    obj.local = 500 + identity;
    obj.point = point;
    return obj;
}

// Exercise both the list replacement and the incremental update in the viewer.
// A rejected full update can have already mutated the name/value table.
void metadata_event(LLViewerObject& obj, int id, Event event)
{
    wire.names = "AttachItemID STRING RW SV " + std::to_string(id);
    if (event == Event::Pair)
    {
        gObjectList.current = &obj;
        wire.task = obj.getID();
        process_name_value(&wire, nullptr);
    }
    else
    {
        assert(event == Event::Full || event == Event::StaleFull);
        assert(event != Event::StaleFull || obj.mLatestRecvPacketID > 0);
        wire.packet = event == Event::Full ? obj.mLatestRecvPacketID + 1 : obj.mLatestRecvPacketID - 1;
        assert(obj.readFull(&wire) == (event == Event::Full));
    }
}

// One test stimulus: repeat the viewer's extraction + registration when an
// accepted identifier reaches an already bound, still-current self root.
// Input 'source' is the root UUID at receipt, independent of its local ID.
void replay_registration(LLViewerObject& obj, LLUUID source, Event event)
{
    if (event != Event::Pair && event != Event::Full) return;
    if (obj.isDead() || obj.getID() != source || obj.getParent() != &avatar ||
        !LLAttachmentsMgr::isAnnouncedByCurrentRegion(&obj) ||
        !avatar.mAttachmentPoints.at(obj.point)->isObjectAttached(&obj) ||
        obj.getAttachmentItemID().notNull()) return;
    auto* pair = obj.getNVPair("AttachItemID");
    if (!pair || pair->getTypeEnum() != NVT_STRING || !pair->getString()) return;
    LLUUID id;
    id.set(pair->getString(), false);
    auto& appearance = LLAppearanceMgr::instance();
    if (id.isNull() || avatar.isWearingAttachment(id) || LLAttachmentsMgr::instance().isWithdrawn(id) ||
        (appearance.getCOFVersion() != LLViewerInventoryCategory::VERSION_UNKNOWN &&
         !appearance.isLinkedInCOF(id))) return;
    appearance.registerAttachment(obj.extractAttachmentItemID());
}

// The driver knows which entries the planner produced. The actual queue does
// not distinguish all of these from an explicit Add. Never infer intent from
// just the point, Add flag or item ID in a viewer.
void omit_satisfied_restore(Scene& s, LLUUID id)
{
    if (!s.mgr.isReallyWorn(id) || !gInventory.cof.contains(id) || s.mgr.isWithdrawn(id)) return;
    assert(!s.mgr.mAttachmentRequests.contains(id)); // actual arrival must have settled this
    std::erase_if(s.mgr.mPendingAttachments, [id](const auto& entry) {
        return entry.mItemID == id && entry.mAttachmentPt == 0 && entry.mAdd;
    });
}

struct Intervention
{
    const char* name;
    bool omitRestore, replayID, delayBind;
};

struct Outcome
{
    bool worn, resent, expiredRequest, gateHeld, detach, deferred;
};

Outcome run_order(const std::string& order, Event route, bool loaded, Intervention test)
{
    Scene s(1, 0);
    s.joints.at(1).mAttachedObjects.clear();
    auto& obj = root_for(s, 1);
    avatar.loaded = loaded;
    LLAppearanceMgr::instance().version = LLViewerInventoryCategory::VERSION_UNKNOWN;
    bool drawable = false, identified = false, sentWhileWorn = false;
    for (char event : order)
    {
        LLTimer::now += .02;
        switch (event)
        {
        case 'I': plan_outfit(); break;
        case 'R': avatar.addChild(&obj); break;
        case 'V': drawable = true; break;
        case 'M':
            identified = true;
            for (int copy = 0; copy != 2; ++copy)
            {
                metadata_event(obj, 1, route);
                if (test.replayID) replay_registration(obj, obj.getID(), route);
            }
            break;
        case 'D':
            if (test.omitRestore && s.mgr.isRequestPendingToSend(1)) omit_satisfied_restore(s, 1);
            sentWhileWorn = s.mgr.isReallyWorn(1);
            s.idle(LLTimer::now);
            sentWhileWorn &= !wire.adds.empty();
            break;
        default: assert(false);
        }
        // Ordering control only. Deliver drawable readiness after the ID using
        // the original deferred-binding path, with no synthetic registration.
        if (drawable && (!test.delayBind || identified) && !obj.mDrawable)
        {
            obj.mDrawable = true;
            avatar.lazyAttach();
        }
    }

    assert(avatar.getAttachmentCount() == 1 && s.joints.at(1).isObjectAttached(&obj));
    assert(wire.adds.size() <= 1 && wire.detaches.empty());
    assert(wire.objectDetaches.empty() || wire.objectDetaches == std::vector<int>{obj.local});
    const auto adds = wire.adds;
    s.idle(9.);
    bool worn = s.mgr.isReallyWorn(1);
    int missing = -1;
    assert(s.mgr.countMissingAttachments(missing) && missing == (worn ? 0 : 1));
    assert(avatar.isWearingAttachment(1) == worn);
    assert(std::count(gInventory.signals.begin(), gInventory.signals.end(), LLUUID{1}) == int(worn));
    bool held = !s.mgr.isOutfitReadyForTeleport();
    s.idle(31.);
    s.idle(33.);
    assert(gInventory.cof == std::set<LLUUID>{1} && gInventory.links.empty());
    assert(wire.adds == adds && !s.mgr.isRequestPendingToSend(1));
    if (test.delayBind) assert(gInventory.signals == uuid_vec_t{1});
    if (test.omitRestore && (test.replayID || test.delayBind) && wire.objectDetaches.empty())
        assert(worn && !held && !expired(1) && s.mgr.isAttachmentStateComplete());
    return {worn, sentWhileWorn, expired(1), held, !wire.objectDetaches.empty(), !gInventory.deferred.empty()};
}

void ordering_matrix()
{
    // R root, V drawable, M decoded metadata, I COF planning, D first dispatch.
    // The pair of precedence constraints leaves 5! / 4 = 30 distinct orders.
    constexpr Intervention trials[] = {
        {"current", false, false, false}, {"omit", true, false, false},
        {"ID", false, true, false}, {"both", true, true, false},
        {"ordered+omit", true, false, true}
    };
    std::ofstream rows("registration.csv");
    rows << "fully_loaded,trial,order,metadata,worn,sent,send_while_worn,expired,gate_held_9s,"
            "object_detach,deferred_link\n";
    std::cout << "Registration replay: loaded trial cases unworn resent expired held@9s objectDetach deferredLink\n";
    for (bool loaded : {false, true})
    {
        for (auto test : trials)
        {
            int cases = 0, missing = 0, redundant = 0, timeouts = 0, held = 0, detaches = 0, links = 0;
            std::string order = "DIMRV";
            do
            {
                if (order.find('R') > order.find('M') || order.find('I') > order.find('D')) continue;
                for (auto route : {Event::Full, Event::Pair})
                {
                    const auto obs = run_order(order, route, loaded, test);
                    rows << loaded << ',' << test.name << ',' << order << ','
                         << (route == Event::Pair ? "pair" : "full") << ',' << obs.worn << ','
                         << wire.adds.size() << ',' << obs.resent << ',' << obs.expiredRequest << ','
                         << obs.gateHeld << ',' << obs.detach << ',' << obs.deferred << '\n';
                    ++cases;
                    missing += !obs.worn;
                    redundant += obs.resent;
                    timeouts += obs.expiredRequest;
                    held += obs.gateHeld;
                    detaches += obs.detach;
                    links += obs.deferred;
                    // Independent oracle from input order, including the
                    // avatar-loaded condition for the planner's ObjectDetach.
                    const auto bind = std::max(order.find('R'), order.find('V'));
                    const bool late = bind < order.find('M') && !test.delayBind;
                    const bool lost = late && !test.replayID;
                    const auto ready = std::max(bind, order.find('M'));
                    const bool resend = !lost && !test.omitRestore && order.find('I') < ready &&
                                        ready < order.find('D');
                    if (obs.worn == lost || obs.resent != resend)
                        std::cerr << "Unexpected result " << test.name << ' ' << loaded << ' ' << order
                                  << " worn " << obs.worn << " resent " << obs.resent << '\n'
                                  << warnings.str() << info_log.str();
                    assert(obs.worn == !lost && obs.resent == resend);
                    assert(obs.expiredRequest == (lost || resend));
                    assert(obs.detach == (loaded && late && bind < order.find('I') &&
                                          (lost || order.find('I') < ready)));
                    assert(obs.gateHeld == (lost || resend || obs.detach));
                }
            } while (std::next_permutation(order.begin(), order.end()));
            assert(cases == 60);
            std::cout << loaded << ' ' << test.name << ' ' << cases << ' ' << missing << ' '
                      << redundant << ' ' << timeouts << ' ' << held << ' ' << detaches << ' ' << links << '\n';
        }
    }
    rows.close();
    assert(rows.good());
}

void bind_identified(Scene& s, int id)
{
    auto& obj = root_for(s, id, s.shared ? 1 : id);
    metadata_event(obj, id, Event::Full);
    obj.mDrawable = true;
    avatar.addChild(&obj);
}

// Reproduce the original 16 queue positions, independently of the late-ID
// trials. A skipped send cannot reorder or lose any other requested item.
void queue_positions()
{
    enum class When { BeforePlan, BeforeSend, AfterSend };
    for (bool omit : {false, true})
    {
        int defects = 0, controls = 0;
        for (bool shared : {true, false})
        for (int target = 1; target <= 16; ++target)
        for (When when : {When::BeforePlan, When::BeforeSend, When::AfterSend})
        {
            Scene s(16, 0, shared);
            for (auto& entry : s.joints) entry.second.mAttachedObjects.clear();
            if (when == When::BeforePlan) bind_identified(s, target);
            plan_outfit();
            uuid_vec_t expected;
            for (int id = 1; id <= 16; ++id)
            {
                if (id == target && when != When::AfterSend)
                {
                    if (when == When::BeforePlan) continue;
                    bind_identified(s, id);
                    assert(s.mgr.isRequestPendingToSend(id) && !s.mgr.mAttachmentRequests.contains(id));
                    if (omit)
                    {
                        omit_satisfied_restore(s, id);
                        continue;
                    }
                }
                expected.push_back(id);
                s.idle(id * .02);
                assert(wire.adds == expected);
                if (id != target || when == When::AfterSend) bind_identified(s, id);
            }
            s.idle(9.);
            bool wrong = !omit && when == When::BeforeSend;
            assert(s.mgr.isOutfitReadyForTeleport() == !wrong);
            assert(avatar.getAttachmentCount() == 16 && gInventory.signals.size() == 16);
            s.idle(31.);
            assert(wire.adds == expected && wire.detaches.empty() && wire.objectDetaches.empty());
            assert(gInventory.cof.size() == 16 && gInventory.links.empty() && gInventory.deferred.empty());
            for (int id = 1; id <= 16; ++id)
                assert(s.mgr.isReallyWorn(id) && expired(id) == (id == target && wrong));
            if (when == When::BeforeSend) defects += expired(target);
            else controls += expired(target);
        }
        std::cout << "16 positions x 2 joint layouts, omit=" << omit << " false expiries "
                  << defects << "/32, controls " << controls << "/64\n";
    }
}

void competing_roots()
{
    // Same root arrival order, distinct inventory IDs. Only the metadata
    // order and whether the two points coincide should change.
    for (bool shared : {false, true})
    for (bool wait : {false, true})
    for (bool replayID : {false, true})
    for (bool reverse : {false, true})
    {
        Scene s(2, 0, shared);
        for (auto& entry : s.joints) entry.second.mAttachedObjects.clear();
        plan_outfit();
        s.idle(.02);
        s.idle(.04);
        auto& first = root_for(s, 1);
        auto& second = root_for(s, 2, shared ? 1 : 2);
        for (auto* obj : {&first, &second})
        {
            obj->mDrawable = !wait;
            avatar.addChild(obj);
        }
        const bool collision = shared && !wait;
        assert(first.isDead() == collision && !second.isDead());
        assert(wire.objectDetaches == (collision ? std::vector<int>{first.local} : std::vector<int>{}));
        for (int id : {reverse ? 2 : 1, reverse ? 1 : 2})
        {
            auto& obj = id == 1 ? first : second;
            metadata_event(obj, id, Event::Pair);
            if (replayID) replay_registration(obj, obj.getID(), Event::Pair);
            obj.mDrawable = true;
            avatar.lazyAttach();
        }
        s.idle(9.);
        assert(avatar.getAttachmentCount() == (collision ? 1 : 2));
        bool recognized = wait || replayID;
        assert(s.mgr.isReallyWorn(1) == (recognized && !collision) && s.mgr.isReallyWorn(2) == recognized);
        s.idle(31.);
        assert(expired(1) == (collision || !recognized) && expired(2) == !recognized);
        assert(gInventory.cof == std::set<LLUUID>({1, 2}) && gInventory.links.empty());
    }

    // True duplicate. Two DIFFERENT roots for one known item must still use
    // the existing duplicate check, including the previous-region safeguard.
    for (bool current : {false, true})
    for (bool deferred : {false, true})
    {
        Scene s(1, 0);
        gInventory.deferUnlink = deferred;
        s.joints[1].mAttachedObjects.clear();
        bind_identified(s, 1);
        auto& old = s.objects.back();
        old.mLastUpdateHost = current ? 2 : 1;
        auto& replacement = root_for(s, 2);
        metadata_event(replacement, 1, Event::Full);
        replacement.mDrawable = true;
        avatar.addChild(&replacement);
        assert(old.isDead() && avatar.getWornAttachment(1) == &replacement);
        assert(wire.objectDetaches == (current ? std::vector<int>{old.local} : std::vector<int>{}));
        assert(gInventory.unlinkRequests == uuid_vec_t{1});
        s.idle(9.);
        // A delayed removal can land after the new root's link check.
        if (deferred)
        {
            assert(gInventory.links.empty());
            gInventory.cof.erase(1);
        }
        else
        {
            assert(gInventory.links.contains(1));
            s.finishLinks();
        }
        s.idle(31.);
        assert(s.mgr.isReallyWorn(1) && gInventory.cof.contains(1) == !deferred);
    }
    std::cout << "Shared point, two unknown IDs: first root retired in both ID orders. "
                 "Distinct points and delayed binding retained both.\n"
                 "Known duplicate: old retirement requested unlink, delayed service left new root unlinked.\n";
}

void detach_effect()
{
    // Inject an accepted retirement outside any post-crossing grace period.
    // Measure the decision to unlink. Packet acceptance, simulator response
    // and inventory service success are outside the replay.
    enum class Kill { BeforeID, BeforeDispatch, AfterDispatch };
    for (bool replayID : {false, true})
    for (bool omit : {false, true})
    for (Kill kill : {Kill::BeforeID, Kill::BeforeDispatch, Kill::AfterDispatch})
    {
        Scene s(1, 0);
        LLTimer::now = 10.;
        s.joints[1].mAttachedObjects.clear();
        avatar.loaded = true;
        auto& obj = root_for(s, 1);
        obj.mDrawable = true;
        avatar.addChild(&obj);
        plan_outfit();
        assert(wire.objectDetaches == std::vector<int>{obj.local});
        if (kill == Kill::BeforeID) obj.markDead();
        metadata_event(obj, 1, Event::Pair);
        if (replayID) replay_registration(obj, obj.getID(), Event::Pair);
        if (kill == Kill::BeforeDispatch) obj.markDead();
        if (omit) omit_satisfied_restore(s, 1);
        s.idle(10.02);
        if (kill == Kill::AfterDispatch) obj.markDead();
        s.idle(41.);
        bool skipped = omit && replayID && kill == Kill::AfterDispatch;
        bool unlink = skipped || (replayID && kill == Kill::BeforeDispatch);
        assert(!s.mgr.isReallyWorn(1) && avatar.getAttachmentCount() == 0);
        assert(wire.adds == (skipped ? uuid_vec_t{} : uuid_vec_t{1}));
        assert(expired(1) == !skipped);
        assert(gInventory.unlinkRequests == (unlink ? uuid_vec_t{1} : uuid_vec_t{}));
    }
    std::cout << "12 simulated retirements: unlink requested only with ID replay before dispatch "
                 "or after an omitted send.\n";
}

void inventory_order()
{
    // Independent availability of the inventory item behind a known COF link.
    for (bool missingAtSend : {false, true})
    {
        Scene s(1, 0);
        s.joints[1].mAttachedObjects.clear();
        plan_outfit();
        wire.expectMissingBase = missingAtSend;
        if (missingAtSend) gInventory.items.erase(1);
        s.idle(.02);
        if (!missingAtSend)
        {
            gInventory.items.erase(1);
            bind_identified(s, 1);
            assert(s.mgr.isReallyWorn(1) && !s.mgr.mAttachmentRequests.contains(1));
        }
        gInventory.items[1].id = 1;
        s.idle(9.);
        s.idle(31.);
        assert(wire.emptyAdds == int(missingAtSend));
        assert(wire.adds == (missingAtSend ? uuid_vec_t{} : uuid_vec_t{1}));
        assert(expired(1) == missingAtSend && s.mgr.isReallyWorn(1) != missingAtSend);
        assert(gInventory.cof.contains(1) && gInventory.links.empty());
    }
    std::cout << "Base item absent at send: empty submission attempted and request expired. "
                 "Absent only at registration: item recognized.\n";
}

void event_boundaries()
{
    for (bool delayed : {false, true})
    {
        Scene s(1, 0);
        s.joints[1].mAttachedObjects.clear();
        plan_outfit();
        s.idle(.02);
        auto& obj = root_for(s, 1);
        // No root in the lookup table yet. Production discards this pair.
        wire.task = obj.getID();
        wire.names = "AttachItemID STRING RW SV 1";
        process_name_value(&wire, nullptr);
        assert(!obj.getNVPair("AttachItemID"));
        obj.mDrawable = !delayed;
        avatar.addChild(&obj);
        s.idle(9.);
        s.idle(31.);
        assert(expired(1) && !s.mgr.isReallyWorn(1) && !s.mgr.isOutfitReadyForTeleport());
        assert(avatar.getAttachmentCount() == (delayed ? 0 : 1));
        // A genuine update after expiry still works without a second send.
        metadata_event(obj, 1, Event::Pair);
        replay_registration(obj, obj.getID(), Event::Pair);
        obj.mDrawable = true;
        avatar.lazyAttach();
        s.idle(33.);
        assert(s.mgr.isReallyWorn(1) && wire.adds == uuid_vec_t{1} && gInventory.links.empty());
        assert(s.mgr.isOutfitReadyForTeleport());
    }

    for (bool bound : {true, false})
    {
        Scene s(2, 0);
        s.joints[1].mAttachedObjects.clear();
        auto& obj = root_for(s, 1);
        obj.mDrawable = bound;
        avatar.addChild(&obj);
        metadata_event(obj, 1, Event::Full);
        replay_registration(obj, obj.getID(), Event::Full);
        metadata_event(obj, 2, Event::StaleFull);
        replay_registration(obj, obj.getID(), Event::StaleFull);
        assert(obj.mLatestRecvPacketID == 1 && std::string(obj.getNVPair("AttachItemID")->getString()) == "2");
        obj.mDrawable = true;
        avatar.lazyAttach();
        // Rejecting the callback alone cannot protect a *future* lazy bind.
        assert(s.mgr.isReallyWorn(1) == bound && s.mgr.isReallyWorn(2) == !bound);
    }
    std::cout << "Pair before root dropped, no invented success without ID. "
                 "Stale full overwrote raw ID before lazy bind, but could not change a bound ID.\n";
}

void negative_controls()
{
    enum class Block { Withdrawn, Reparented, OldHost, WrongSource, Removed, Occupied };
    for (auto block : {Block::Withdrawn, Block::Reparented, Block::OldHost, Block::WrongSource,
                       Block::Removed, Block::Occupied})
    {
        Scene s(2, 0);
        s.joints[1].mAttachedObjects.clear();
        plan_outfit();
        s.idle(.02);
        s.idle(.04);
        bind_identified(s, 2);
        auto& obj = root_for(s, 1);
        obj.mDrawable = true;
        avatar.addChild(&obj);
        LLUUID source = obj.getID();
        switch (block)
        {
        case Block::Withdrawn: s.mgr.replaceOutfit({2}); gInventory.cof.erase(1); break;
        case Block::Reparented: obj.parent = &s.objects.front(); break;
        case Block::OldHost: obj.mLastUpdateHost = 1; break;
        case Block::WrongSource: source = 777; break;
        case Block::Removed: obj.markDead(); break;
        case Block::Occupied: break;
        }
        metadata_event(obj, block == Block::Occupied ? 2 : 1, Event::Pair);
        const auto signals = gInventory.signals;
        replay_registration(obj, source, Event::Pair);
        s.idle(9.);
        assert(gInventory.signals == signals && !s.mgr.isReallyWorn(1) && s.mgr.isReallyWorn(2));
        assert(wire.adds == uuid_vec_t({1, 2}) && wire.objectDetaches.empty() && wire.detaches.empty());
        assert(gInventory.cof.contains(1) == (block != Block::Withdrawn) && gInventory.links.empty());
    }

    // The old packet UUID cannot address a new root reusing a local ID.
    {
        Scene s(1, 0);
        s.joints[1].mAttachedObjects.clear();
        auto& old = root_for(s, 1);
        old.markDead();
        auto& next = root_for(s, 2);
        next.local = old.local;
        next.mDrawable = true;
        avatar.addChild(&next);
        gObjectList.current = &next;
        wire.task = old.getID();
        wire.names = "AttachItemID STRING RW SV 1";
        process_name_value(&wire, nullptr);
        assert(!next.getNVPair("AttachItemID") && !s.mgr.isReallyWorn(1));
        metadata_event(next, 1, Event::Pair);
        replay_registration(next, next.getID(), Event::Pair);
        assert(avatar.getWornAttachment(1) == &next);
    }

    // The automatic restore and explicit default-point Add have identical
    // queue fields. This experiment knows the source, production needs it too.
    LLAttachmentsMgr::AttachmentsInfo automatic{};
    for (int action = 0; action < 4; ++action)
    {
        Scene s(1, 0);
        if (action == 0)
        {
            s.joints[1].mAttachedObjects.clear();
            plan_outfit();
            automatic = s.mgr.mPendingAttachments.front();
            bind_identified(s, 1);
            omit_satisfied_restore(s, 1);
        }
        else if (action == 1)
        {
            assert(s.mgr.addAttachmentRequest(1, 0, true));
            const auto& explicitAdd = s.mgr.mPendingAttachments.front();
            assert(explicitAdd.mItemID == automatic.mItemID && explicitAdd.mAdd == automatic.mAdd &&
                   explicitAdd.mAttachmentPt == automatic.mAttachmentPt);
        }
        else if (action == 2) assert(s.mgr.addAttachmentRequest(1, 7, false));
        else s.mgr.refreshAttachments();
        s.idle(.1);
        assert(wire.adds == (action == 0 ? uuid_vec_t{} : uuid_vec_t{1}));
        if (action == 2) assert(wire.point == 7);
        if (action == 3) assert(wire.point == (1 | ATTACHMENT_ADD));
    }
    std::cout << "Late-event guards and explicit requests passed. "
                 "Default Add and automatic restore have indistinguishable queue fields.\n";
}

void registration_replays()
{
    ordering_matrix();
    queue_positions();
    competing_roots();
    detach_effect();
    inventory_order();
    event_boundaries();
    negative_controls();
}
