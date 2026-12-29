// SPDX-License-Identifier: GPL-3.0-or-later
// Included only by outfit_delivery.cpp. Replay viewer-thread callbacks at the
// decoded name/value boundary. No socket, renderer, inventory server or retries.
// The pre-fix matrix is preserved at 24fa768866b. This fixture delivers
// events only. All decisions, including cancellation, are the viewer's.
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
    obj.mLatestRecvPacketID = 100;
    obj.point = point;
    return obj;
}

// Exercise both the list replacement and the incremental update in the viewer.
// A rejected full update must leave the accepted identity intact.
void metadata_event(LLViewerObject& obj, int id, Event event)
{
    wire.names = "AttachItemID STRING RW SV " + std::to_string(id);
    if (event == Event::Pair)
    {
        wire.packet = std::max(wire.packet + 1, obj.mLatestRecvPacketID + 1);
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

void ordering_matrix()
{
    // R root, V drawable, M decoded metadata, I COF planning, D first dispatch.
    // 30 legal orders x two UDP routes x two avatar load states x RLVa on/off.
    std::ofstream rows("registration.csv");
    rows << "fully_loaded,trial,order,metadata,worn,sent,send_while_worn,expired,gate_held_9s,"
            "object_detach,deferred_link\n";
    for (bool restricted : {false, true})
    for (bool loaded : {false, true})
    {
        int cases = 0, sends = 0;
        std::string order = "DIMRV";
        do
        {
            if (order.find('R') > order.find('M') || order.find('I') > order.find('D')) continue;
            for (auto route : {Event::Full, Event::Pair})
            {
                Scene s(1, 0);
                s.joints.at(1).mAttachedObjects.clear();
                auto& obj = root_for(s, 1);
                avatar.loaded = loaded;
                RlvActions::enabled = restricted;
                LLAppearanceMgr::instance().version = LLViewerInventoryCategory::VERSION_UNKNOWN;
                bool resent = false;
                for (char event : order)
                {
                    LLTimer::now += .02;
                    switch (event)
                    {
                    case 'I': plan_outfit(); break;
                    case 'R': avatar.addChild(&obj); break;
                    case 'V': obj.mDrawable = true; avatar.lazyAttach(); break;
                    case 'M':
                        metadata_event(obj, 1, route);
                        metadata_event(obj, 1, route);
                        break;
                    case 'D':
                        resent = s.mgr.isReallyWorn(1);
                        s.idle(LLTimer::now);
                        resent &= !wire.adds.empty();
                        break;
                    default: assert(false);
                    }
                }
                const auto ready = std::max(order.find('V'), order.find('M'));
                const bool shouldSend = order.find('D') < ready;
                s.idle(9.);
                const bool held = !s.mgr.isOutfitReadyForTeleport();
                s.idle(31.);
                s.idle(33.);
                bool worn = s.mgr.isReallyWorn(1);
                rows << loaded << ',' << (restricted ? "rlva" : "viewer") << ',' << order << ','
                     << (route == Event::Pair ? "pair" : "full") << ',' << worn << ','
                     << wire.adds.size() << ',' << resent << ',' << expired(1) << ',' << held << ','
                     << wire.objectDetaches.size() << ',' << gInventory.deferred.size() << '\n';
                if (!worn || held || resent || expired(1) || wire.adds.size() != size_t(shouldSend))
                    std::cerr << "Unexpected result " << order << " loaded=" << loaded << " worn=" << worn
                              << " gate=" << held << " sends=" << wire.adds.size() << '\n'
                              << warnings.str() << info_log.str();
                assert(worn && !held && !resent && !expired(1) && s.mgr.isAttachmentStateComplete());
                assert(wire.adds.size() == size_t(shouldSend) && wire.detaches.empty() && wire.objectDetaches.empty());
                assert(avatar.getAttachmentCount() == 1 && avatar.getWornAttachment(1) == &obj);
                assert(!avatar.isWearingAttachment({}) && !avatar.getWornAttachment({}));
                int missing = -1;
                assert(s.mgr.countMissingAttachments(missing) && missing == 0);
                assert(gInventory.signals == uuid_vec_t{1} && gInventory.wearChecks == 1);
                assert(avatar.rigUpdates == 1 && gRlvHandler.binds == int(restricted));
                assert(gRlvHandler.items == int(restricted));
                assert(RlvAttachmentLockWatchdog::instance().registered == int(restricted));
                assert(gInventory.cof == std::set<LLUUID>{1} && gInventory.links.empty());
                assert(gInventory.deferred.empty() && gInventory.unlinkRequests.empty());
                ++cases;
                sends += static_cast<int>(wire.adds.size());
            }
        } while (std::next_permutation(order.begin(), order.end()));
        assert(cases == 60 && sends == 36);
        std::cout << "Registration loaded=" << loaded << " rlva=" << restricted << " cases=" << cases
                  << " necessary sends=" << sends << " unworn, redundant, expired, held, detached, deferred=0\n";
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
                if (when == When::BeforeSend) bind_identified(s, id);
                continue;
            }
            expected.push_back(id);
            s.idle(id * .02);
            assert(wire.adds == expected);
            bind_identified(s, id);
        }
        s.idle(9.);
        assert(s.mgr.isOutfitReadyForTeleport());
        assert(avatar.getAttachmentCount() == 16 && gInventory.signals.size() == 16);
        s.idle(31.);
        assert(wire.adds == expected && wire.detaches.empty() && wire.objectDetaches.empty());
        assert(gInventory.cof.size() == 16 && gInventory.links.empty() && gInventory.deferred.empty());
        for (int id = 1; id <= 16; ++id) assert(s.mgr.isReallyWorn(id) && !expired(id));
        if (when == When::BeforeSend) defects += expired(target);
        else controls += expired(target);
    }
    std::cout << "16 positions x 2 joint layouts, false expiries "
              << defects << "/32, controls " << controls << "/64\n";
}

void competing_roots()
{
    for (bool shared : {false, true})
    for (bool wait : {false, true})
    for (bool reverse : {false, true})
    for (bool loaded : {false, true})
    {
        Scene s(2, 0, shared);
        for (auto& entry : s.joints) entry.second.mAttachedObjects.clear();
        avatar.loaded = loaded;
        auto& first = root_for(s, 1);
        auto& second = root_for(s, 2, shared ? 1 : 2);
        for (auto* obj : {&first, &second})
        {
            obj->mDrawable = !wait;
            avatar.addChild(obj);
        }
        assert(!first.isDead() && !second.isDead() && gInventory.signals.empty());
        assert(avatar.getAttachmentCount() == (wait ? 0 : 2));
        s.mgr.refreshAttachments();
        assert(s.mgr.mPendingAttachments.empty());
        plan_outfit();
        s.idle(.02);
        s.idle(.04);
        assert(wire.adds == uuid_vec_t({1, 2}) && wire.objectDetaches.empty());
        for (int id : {reverse ? 2 : 1, reverse ? 1 : 2})
        {
            auto& obj = id == 1 ? first : second;
            metadata_event(obj, id, Event::Pair);
            obj.mDrawable = true;
            avatar.lazyAttach();
        }
        s.idle(9.);
        assert(avatar.getAttachmentCount() == 2 && avatar.getWornAttachment(1) == &first);
        assert(avatar.getWornAttachment(2) == &second && s.mgr.isOutfitReadyForTeleport());
        s.idle(31.);
        assert(!expired(1) && !expired(2) && gInventory.signals.size() == 2);
        assert(gInventory.cof == std::set<LLUUID>({1, 2}) && gInventory.links.empty());
    }

    // True same-item replacement still removes the previous root. No
    // unlink should be requested regardless of inventory service timing.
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
        s.idle(9.);
        s.idle(31.);
        assert(gInventory.unlinkRequests.empty() && gInventory.links.empty());
        assert(s.mgr.isReallyWorn(1) && gInventory.cof.contains(1));
    }
    // A drawable from a previous visit finishes binding after a current
    // object. Its saved metadata cannot retire the new visit's worn root.
    for (bool crossing : {true, false})
    {
        Scene s(1, 0);
        s.joints[1].mAttachedObjects.clear();
        bind_identified(s, 1);
        auto& current = s.objects.back();
        auto& delayed = root_for(s, 2);
        metadata_event(delayed, 1, Event::Full);
        if (crossing) delayed.mLastUpdateHost = 1;
        else delayed.mLastUpdateTime = gAgent.getRegionChangeStartTime() - 1.;
        delayed.mDrawable = true;
        const auto signals = gInventory.signals;
        avatar.addChild(&delayed);
        assert(!current.isDead() && avatar.getWornAttachment(1) == &current);
        assert(delayed.getAttachmentItemID().isNull() && !delayed.isDead());
        assert(!delayed.getNVPair("AttachItemID"));
        assert(gInventory.signals == signals && wire.objectDetaches.empty());
        assert(gInventory.unlinkRequests.empty() && gInventory.cof.contains(1));
    }
    // The viewer may reconnect a drawable to an existing joint. A repeated
    // physical bind must not register the same item again.
    {
        Scene s(1, 0);
        s.joints[1].mAttachedObjects.clear();
        bind_identified(s, 1);
        auto& current = s.objects.back();
        const auto signals = gInventory.signals;
        assert(avatar.attachObject(&current));
        assert(gInventory.signals == signals && avatar.getWornAttachment(1) == &current);
        assert(wire.objectDetaches.empty() && gInventory.unlinkRequests.empty());
    }
    std::cout << "Distinct roots retained, real same-item replacement preserved the COF link.\n";
}

void detach_effect()
{
    // An unknown item is no longer a removal candidate. Retire the object
    // independently to check that the viewer never resurrects a dead root.
    for (bool dispatch : {false, true})
    {
        Scene s(1, 0);
        s.joints[1].mAttachedObjects.clear();
        avatar.loaded = true;
        auto& obj = root_for(s, 1);
        obj.mDrawable = true;
        avatar.addChild(&obj);
        plan_outfit();
        assert(wire.objectDetaches.empty());
        if (dispatch) s.idle(.02);
        obj.markDead();
        metadata_event(obj, 1, Event::Pair);
        s.idle(.04);
        s.idle(31.);
        assert(wire.adds == uuid_vec_t{1} && expired(1));
        assert(!s.mgr.isReallyWorn(1) && avatar.getAttachmentCount() == 0);
        assert(gInventory.unlinkRequests.empty() && gInventory.signals.empty());
    }
    Scene s(2, 0);
    avatar.loaded = true;
    gInventory.complete = false;
    gInventory.cof.erase(1);
    plan_outfit();
    assert(wire.objectDetaches.empty());
    gInventory.complete = true;
    gInventory.cof.insert(1);
    gInventory.items.erase(1);
    LLAppearanceMgr::instance().plan({gInventory.getItem(102)});
    assert(wire.objectDetaches.empty());
}

void inventory_order()
{
    for (bool missingAtSend : {false, true})
    {
        Scene s(2, 0);
        s.joints[1].mAttachedObjects.clear();
        plan_outfit();
        if (missingAtSend) gInventory.items.erase(1);
        s.idle(.02);
        if (missingAtSend)
        {
            assert(wire.adds.empty() && s.mgr.isRequestPendingToSend(1));
            s.idle(.04);
            assert(wire.adds == uuid_vec_t{2});
            bind_identified(s, 2);
            gInventory.items[1].id = 1;
            s.idle(.06);
            assert(wire.adds == uuid_vec_t({2, 1}));
            bind_identified(s, 1);
        }
        else
        {
            gInventory.items.erase(1);
            bind_identified(s, 1);
            assert(s.mgr.isReallyWorn(1) && !s.mgr.mAttachmentRequests.contains(1));
            gInventory.items[1].id = 1;
            s.idle(.04);
            bind_identified(s, 2);
            assert(wire.adds == uuid_vec_t({1, 2}));
        }
        s.idle(9.);
        s.idle(31.);
        assert(!expired(1) && s.mgr.isReallyWorn(1) && s.mgr.isReallyWorn(2));
        assert(gInventory.cof.contains(1) && gInventory.links.empty());
    }
    for (bool cancel : {false, true})
    {
        Scene s(1, 0);
        s.joints[1].mAttachedObjects.clear();
        plan_outfit();
        gInventory.items.erase(1);
        s.idle(.1);
        if (cancel) s.mgr.removeFromOutfit(1);
        s.idle(31.);
        gInventory.items[1].id = 1;
        s.idle(35.);
        assert(wire.adds.empty() && !s.mgr.isRequestPendingToSend(1));
        assert(s.mgr.isAttachmentStateComplete() && !expired(1));
    }
    std::cout << "Inventory missing before dispatch, at registration, on cancellation and through timeout passed.\n";
}

void event_boundaries()
{
    // A cold disk drawable is visible before a current announcement.
    // An early pair survives that gap, but a subsequent removal wins.
    for (bool early : {true, false})
    for (bool removed : {true, false})
    {
        Scene s(1, 0);
        s.joints[1].mAttachedObjects.clear();
        plan_outfit();
        auto& obj = root_for(s, 1);
        obj.mLatestRecvPacketID = LLAttachmentIdentity::NONE;
        obj.mLastUpdateHost = 0;
        obj.mDrawable = true;
        wire.task = obj.getID();
        wire.packet = 97;
        wire.names = "AttachItemID STRING RW SV 1";
        gObjectList.current = nullptr;
        if (early) process_name_value(&wire, nullptr);
        avatar.addChild(&obj);
        assert(obj.getAttachmentItemID().isNull() && gInventory.signals.empty());
        gObjectList.current = &obj;
        if (removed)
        {
            wire.packet = 98;
            LLViewerObject::applyAttachmentPair(&wire, obj.getID(), &obj, "AttachItemID", true);
        }
        obj.mLastUpdateHost = 2;
        wire.names.clear();
        wire.packet = 100;
        assert(obj.readFull(&wire));
        assert(s.mgr.isReallyWorn(1) == (early && !removed));
        assert(gInventory.signals.size() == size_t(early && !removed));
        metadata_event(obj, 1, Event::Pair);
        assert(s.mgr.isReallyWorn(1) && gInventory.signals == uuid_vec_t{1});
    }
    for (bool delayed : {false, true})
    for (bool early : {false, true})
    {
        Scene s(1, 0);
        s.joints[1].mAttachedObjects.clear();
        plan_outfit();
        s.idle(.02);
        auto& obj = root_for(s, 1);
        if (early)
        {
            wire.task = obj.getID();
            wire.packet = 99;
            wire.names = "AttachItemID STRING RW SV 1";
            process_name_value(&wire, nullptr);
        }
        obj.mDrawable = !delayed;
        avatar.addChild(&obj);
        obj.mDrawable = true;
        avatar.lazyAttach();
        s.idle(9.);
        s.idle(31.);
        assert(avatar.getAttachmentCount() == 1 && gInventory.deferred.empty());
        assert(expired(1) == !early && s.mgr.isReallyWorn(1) == early);
        assert(s.mgr.isOutfitReadyForTeleport() == early);
        metadata_event(obj, 1, Event::Pair);
        s.idle(33.);
        assert(s.mgr.isReallyWorn(1) && wire.adds == uuid_vec_t{1} && gInventory.links.empty());
        assert(s.mgr.isOutfitReadyForTeleport() && gInventory.signals == uuid_vec_t{1});
    }

    for (bool bound : {true, false})
    {
        Scene s(2, 0);
        s.joints[1].mAttachedObjects.clear();
        auto& obj = root_for(s, 1);
        obj.mDrawable = bound;
        avatar.addChild(&obj);
        metadata_event(obj, 1, Event::Full);
        metadata_event(obj, 2, Event::StaleFull);
        assert(obj.mLatestRecvPacketID == 101 && obj.getAttachmentItemIDFromNV() == LLUUID{1});
        obj.mDrawable = true;
        avatar.lazyAttach();
        assert(s.mgr.isReallyWorn(1) && !s.mgr.isReallyWorn(2));
    }
    std::cout << "Pair before root, no ID through expiry, stale metadata and delayed drawable passed.\n";
}

void negative_controls()
{
    // A name rejected while bound must not come back as a new claim
    // when the same object changes parent twice without fresh metadata.
    for (auto event : {Event::Full, Event::Pair})
    for (bool withdrawn : {true, false})
    {
        Scene s(2, 0);
        auto& joint = s.joints[1];
        joint.mAttachedObjects.clear();
        bind_identified(s, 2);
        auto& owner = s.objects.back();
        auto& pending = root_for(s, 1);
        pending.mDrawable = true;
        avatar.addChild(&pending);
        if (withdrawn) s.mgr.replaceOutfit({2});
        metadata_event(pending, withdrawn ? 1 : 2, event);
        assert(pending.getAttachmentItemID().isNull());
        const auto signals = gInventory.signals;
        avatar.addChild(&pending);
        assert(!owner.isDead() && pending.getAttachmentItemID().isNull() && gInventory.signals == signals);
        s.mgr.endBoundIdentity(pending);
        joint.removeObject(&pending);
        pending.parent = nullptr;
        avatar.addChild(&pending);
        assert(!owner.isDead() && avatar.getWornAttachment(2) == &owner);
        assert(pending.getAttachmentItemID().isNull() && gInventory.signals == signals);
        assert(wire.objectDetaches.empty() && gInventory.unlinkRequests.empty());
        assert(s.mgr.addAttachmentRequest(1, 0, true));
        metadata_event(pending, 1, Event::Pair);
        assert(s.mgr.isReallyWorn(1) && s.mgr.isReallyWorn(2));
    }
    // The old owner leaves after, rather than before, the new item's ID.
    // Only the still-current, uniquely identified replacement may succeed.
    for (auto event : {Event::Full, Event::Pair})
    for (int action = 0; action < 7; ++action)
    {
        Scene s(1, 0);
        s.joints[1].mAttachedObjects.clear();
        bind_identified(s, 1);
        auto& owner = s.objects.back();
        auto& replacement = root_for(s, 2);
        replacement.mDrawable = true;
        avatar.addChild(&replacement);
        metadata_event(replacement, 1, event);
        gObjectList.current = &replacement;
        assert(!owner.isDead() && replacement.getAttachmentItemID().isNull());
        assert(s.mgr.mHeldIdentities.size() == 1);
        switch (action)
        {
        case 1: s.mgr.removeFromOutfit(1); break;
        case 2: replacement.mLastUpdateHost = 1; break;
        case 3: replacement.markDead(); break;
        case 4:
            ++wire.packet;
            LLViewerObject::applyAttachmentPair(&wire, replacement.getID(), &replacement, "AttachItemID", true);
            break;
        case 5:
            gAgent.visit = 1.;
            replacement.mLastUpdateTime = 2.; // new visit, earlier identity
            break;
        case 6:
        {
            auto& second = root_for(s, 3);
            second.mDrawable = true;
            avatar.addChild(&second);
            metadata_event(second, 1, event);
            gObjectList.current = &replacement;
            gObjectList.other = &second;
            break;
        }
        }
        owner.markDead();
        assert(s.mgr.isReallyWorn(1) == (action == 0));
        if (!action)
        {
            assert(gInventory.cof.contains(1) && gInventory.unlinkRequests.empty());
            assert(s.mgr.mHeldIdentities.empty() && avatar.getWornAttachment(1) == &replacement);
        }
        if (gObjectList.other) gObjectList.other->markDead();
        if (!replacement.isDead()) replacement.markDead();
        assert(s.mgr.mHeldIdentities.empty() && wire.objectDetaches.empty());
    }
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
        switch (block)
        {
        case Block::Withdrawn: s.mgr.replaceOutfit({2}); gInventory.cof.erase(1); break;
        case Block::Reparented: obj.parent = &s.objects.front(); break;
        case Block::OldHost: obj.mLastUpdateHost = 1; break;
        case Block::WrongSource: wire.sender = 1; break;
        case Block::Removed: obj.markDead(); break;
        case Block::Occupied: break;
        }
        const auto signals = gInventory.signals;
        metadata_event(obj, block == Block::Occupied ? 2 : 1, Event::Pair);
        s.idle(9.);
        assert(gInventory.signals == signals && !s.mgr.isReallyWorn(1) && s.mgr.isReallyWorn(2));
        assert(wire.adds == uuid_vec_t({1, 2}) && wire.objectDetaches.empty() && wire.detaches.empty());
        assert(gInventory.cof.contains(1) == (block != Block::Withdrawn) && gInventory.links.empty());
    }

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
    assert(avatar.getWornAttachment(1) == &next);
}

void explicit_actions()
{
    for (int action = 0; action < 4; ++action)
    {
        Scene s(1, 0);
        s.joints[1].mAttachedObjects.clear();
        plan_outfit();
        if (action == 1) assert(s.mgr.addAttachmentRequest(1, 0, true));
        if (action == 2) assert(s.mgr.addAttachmentRequest(1, 7, false));
        bind_identified(s, 1);
        s.idle(.1);
        if (action == 3)
        {
            assert(wire.adds.empty());
            s.mgr.refreshAttachments();
            s.idle(.2);
        }
        assert(wire.adds == (action == 0 ? uuid_vec_t{} : uuid_vec_t{1}));
        if (action == 1) assert(wire.point == ATTACHMENT_ADD);
        if (action == 2) assert(wire.point == 7);
        if (action == 3) assert(wire.point == (1 | ATTACHMENT_ADD));
    }
    for (bool temp : {true, false})
    {
        Scene s(1, 0);
        s.joints[1].mAttachedObjects.clear();
        gInventory.cof.clear();
        if (!temp) assert(s.mgr.addAttachmentRequest(1, 0, true));
        s.idle(.1);
        auto& obj = root_for(s, 1);
        obj.mDrawable = true;
        avatar.addChild(&obj);
        const LLUUID item = temp ? obj.getID() : LLUUID{1};
        metadata_event(obj, item.n, Event::Pair);
        s.idle(.2);
        assert(s.mgr.isReallyWorn(item) && obj.isTempAttachment() == temp);
        assert(gInventory.links.contains(1) == !temp && gInventory.deferred.empty());
        s.finishLinks();
    }
    std::cout << "Withdrawal, source, reuse, conflicting owners, Add, Replace, refresh and temporary attachments passed.\n";
}

// A stale COF callback is not allowed to retire a newer link request for
// the same item. Inventory can release its callback without calling fire.
void asynchronous_links()
{
    for (bool fireOld : {false, true})
    {
        Scene s(1, 0);
        auto& joint = s.joints.at(1);
        joint.mAttachedObjects.clear();
        gInventory.cof.clear();
        assert(s.mgr.addAttachmentRequest(1, 0, true));
        s.idle(.02);
        bind_identified(s, 1);
        s.idle(.04);
        assert(gInventory.links.contains(1));
        auto old = gInventory.links.extract(1);
        s.mgr.removeFromOutfit(1);
        gInventory.cof.erase(1);
        s.objects.back().markDead();
        assert(s.mgr.addAttachmentRequest(1, 7, true));
        s.idle(.06);
        bind_identified(s, 1);
        s.idle(.08);
        assert(gInventory.links.contains(1) && s.mgr.mPendingAttachLinks.count(1));
        if (fireOld) old.mapped()->fire(101);
        old = {};
        assert(s.mgr.mPendingAttachLinks.count(1) && !s.mgr.isAttachmentStateComplete());
        gInventory.links.clear(); // link already appeared, no fire
        assert(s.mgr.isAttachmentStateComplete() && s.mgr.mLinkCallbacks.empty());
        assert(gInventory.cof.contains(1) && s.mgr.isReallyWorn(1));
    }

    for (bool withdraw : {false, true})
    {
        Scene s(1, 0);
        s.joints[1].mAttachedObjects.clear();
        gInventory.cof.clear();
        assert(s.mgr.addAttachmentRequest(1, 0, true));
        s.idle(.02);
        gInventory.items.erase(1);
        bind_identified(s, 1);
        s.idle(.04);
        assert(gInventory.deferred.empty() && s.mgr.mPendingAttachLinks.contains(1));
        if (withdraw) s.mgr.removeFromOutfit(1);
        gInventory.items[1].id = 1;
        s.idle(.06);
        assert(gInventory.links.contains(1) == !withdraw);
        s.finishLinks();
        assert(gInventory.cof.contains(1) == !withdraw);
    }
    for (bool refresh : {false, true})
    {
        Scene s(1, 0);
        s.joints[1].mAttachedObjects.clear();
        plan_outfit();
        bind_identified(s, 1);
        if (refresh) s.mgr.refreshAttachments();
        s.idle(.02);
        assert(wire.adds.size() == size_t(refresh));
        gInventory.cof.clear();
        LLAppearanceMgr::instance().registerAttachment(1);
        s.idle(.04);
        assert(gInventory.links.empty() && gInventory.cof.empty());
    }
    std::cout << "Stale and omitted callbacks, missing link targets, early restore and refresh passed.\n";
}

void inventory_intent_boundaries()
{
    // The local removal decision precedes the inventory service's response.
    // No outgoing attach, registered item or request timer can identify it.
    for (bool base : {true, false})
    for (auto route : {Event::Full, Event::Pair})
    for (int action : {0, 1, 2, 3})
    {
        Scene s(1, 0);
        s.joints.at(1).mAttachedObjects.clear();
        auto& root = root_for(s, 1);
        root.mDrawable = true;
        avatar.addChild(&root);
        if (!base) gInventory.items.erase(1);
        assert(root.getAttachmentItemID().isNull() && s.mgr.isAttachmentStateComplete());
        s.mgr.removeFromOutfit(1);
        metadata_event(root, 1, route);
        assert(gInventory.signals.empty() && root.getAttachmentItemID().isNull());
        assert(!s.mgr.addAttachmentRestore(1));
        gInventory.items[1].id = 1;
        if (!action)
        {
            gInventory.cof.clear();
            plan_outfit();
            assert(!s.mgr.mAwaitingArrival.count(1));
            metadata_event(root, 1, route);
            s.idle(1.);
            assert(gInventory.signals.empty() && gInventory.links.empty() && wire.adds.empty());
            continue;
        }
        if (action == 1) assert(s.mgr.addAttachmentRequest(1, 0, true));
        if (action == 2) s.mgr.reselectOutfitItem(1);
        if (action == 3) s.mgr.replaceOutfit({1});
        gInventory.cof.clear(); // old unlink arrives before the replacement link
        metadata_event(root, 1, route);
        assert(gInventory.signals == uuid_vec_t{1} && s.mgr.isReallyWorn(1));
    }

    // Identity can arrive before either the real link or the inventory
    // target. The partial folder cannot authorize a detach or a new link.
    for (auto route : {Event::Full, Event::Pair})
    for (bool unknown : {true, false})
    for (bool linkFirst : {true, false})
    for (bool requested : {false, true})
    {
        Scene s(1, 0);
        s.joints.at(1).mAttachedObjects.clear();
        avatar.loaded = true;
        if (requested)
        {
            plan_outfit();
            s.idle(.02);
        }
        auto& root = root_for(s, 1);
        root.mDrawable = true;
        avatar.addChild(&root);
        gInventory.complete = false;
        gInventory.cof.clear();
        gInventory.items.erase(1);
        LLAppearanceMgr::instance().version = unknown ? LLViewerInventoryCategory::VERSION_UNKNOWN : 1;
        metadata_event(root, 1, route);
        assert(s.mgr.isReallyWorn(1) && gInventory.signals == uuid_vec_t{1});
        if (linkFirst) gInventory.cof.insert(1);
        else gInventory.items[1].id = 1;
        LLAppearanceMgr::instance().version = 1;
        LLAppearanceMgr::instance().plan({});
        s.idle(1.);
        assert(gInventory.links.empty() && gInventory.deferred.empty() && wire.objectDetaches.empty());
        gInventory.items[1].id = 1;
        gInventory.cof.insert(1);
        gInventory.complete = true;
        plan_outfit();
        s.idle(2.);
        assert(s.mgr.isReallyWorn(1) && !s.mgr.isWithdrawn(1));
        assert(wire.adds.size() == size_t(requested) && wire.objectDetaches.empty() && gInventory.links.empty());
    }
    Scene unrelated(1, 0);
    for (int id = 1000; id < 2000; ++id) unrelated.mgr.removeFromOutfit(id);
    assert(unrelated.mgr.mAwaitingArrival.empty());
    {
        Scene s(1, 0);
        s.joints.at(1).mAttachedObjects.clear();
        s.mgr.removeFromOutfit(1);
        s.mgr.reselectOutfitItem(1);
        s.mgr.removeFromOutfit(1);
        gInventory.cof.clear();
        gInventory.complete = false;
        plan_outfit();
        assert(!s.mgr.acceptsLateAttachment(1));
        gInventory.complete = true;
        plan_outfit();
        assert(s.mgr.mAwaitingArrival.empty() && !s.mgr.acceptsLateAttachment(1));
    }
    {
        Scene s(1, 0);
        s.joints.at(1).mAttachedObjects.clear();
        plan_outfit();
        gInventory.complete = false;
        gInventory.cof.clear();
        s.idle(.02);
        assert(wire.adds.empty() && s.mgr.isRequestPendingToSend(1));
        gInventory.complete = true;
        gInventory.cof.insert(1);
        s.idle(.04);
        assert(wire.adds == uuid_vec_t{1});
    }
    {
        Scene s(1, 0);
        s.joints.at(1).mAttachedObjects.clear();
        auto& root = root_for(s, 1);
        root.mDrawable = true;
        avatar.addChild(&root);
        LLAppearanceMgr::instance().version = LLViewerInventoryCategory::VERSION_UNKNOWN;
        gInventory.complete = false;
        gInventory.cof.clear();
        metadata_event(root, 1, Event::Pair);
        s.mgr.refreshAttachments();
        s.idle(.02);
        LLAppearanceMgr::instance().version = 1;
        LLAppearanceMgr::instance().registerAttachment(1);
        s.idle(.04);
        assert(wire.adds == uuid_vec_t{1} && gInventory.cof.empty() && gInventory.links.empty());
    }
    std::cout << "Unidentified-root withdrawal, reselect, partial COF and inventory order passed.\n";
}

void packet_controls()
{
    for (bool delayed : {false, true})
    {
        Scene s(1, 0);
        s.joints.at(1).mAttachedObjects.clear();
        auto& obj = root_for(s, 1);
        obj.mDrawable = !delayed;
        avatar.addChild(&obj);
        gObjectList.current = &obj;
        wire.packet = 104;
        wire.task = obj.getID();
        for (auto value : {"AttachItemID STRING RW SV 0", "AttachItemID STRING RW SV invalid",
                           "AttachItemIDOther STRING RW SV 1"})
        {
            wire.names = value;
            process_name_value(&wire, nullptr);
        }
        assert(gInventory.signals.empty() && obj.getAttachmentItemIDFromNV().isNull());
        wire.names = "AttachItemID STRING RW SV 1";
        process_name_value(&wire, nullptr);
        wire.packet = 102; // newer than the object, older than the pair
        wire.names = "AttachItemID STRING RW SV 2\nOther STRING RW SV 9";
        assert(obj.readFull(&wire));
        assert(obj.getAttachmentItemIDFromNV() == LLUUID{1} && obj.getNVPair("Other"));
        obj.mDrawable = true;
        avatar.lazyAttach();
        assert(avatar.getWornAttachment(1) == &obj && gInventory.signals == uuid_vec_t{1});
    }
    std::cout << "Malformed, unrelated and reordered name values passed.\n";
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
    explicit_actions();
    asynchronous_links();
    inventory_intent_boundaries();
    packet_controls();
}
