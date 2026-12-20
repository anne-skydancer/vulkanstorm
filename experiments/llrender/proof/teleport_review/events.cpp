// SPDX-License-Identifier: GPL-3.0-or-later
// Independent characterization only. A successful run means the reported behaviors were reproduced.
#include "teleport/teleport_core.h"
#include "teleport/teleport_coords.h"
#include "teleport/teleport_retire.h"
#include <iostream>
#include <stdexcept>
using namespace vkstorm::teleport;

void require(bool ok, const char* text)
{
    if (!ok)
        throw std::runtime_error(text);
}
const Config         cfg{};
const RegionIdentity a{ 1, makeRegionHandle(256000, 256000), { 0x0a000001, 13000 } };
const RegionIdentity b{ 2, makeRegionHandle(256256, 256000), { 0x0a000002, 13001 } };
const RegionIdentity b2{ 3, b.handle, { 0x0a000003, 13002 } };

FinishActions finish(StateMachine& sm, double t, const RegionIdentity& current = a)
{
    FinishEvent event{};
    event.agent_id_matches = true;
    event.current_region   = current;
    event.target_region    = b;
    return sm.onTeleportFinish(event, t, cfg);
}
MovementActions movement(StateMachine& sm, RegionIdentity from, RegionIdentity dest)
{
    MovementCompleteEvent event{};
    event.agent_id_matches   = true;
    event.session_id_matches = true;
    event.current_region     = from;
    event.target_region      = dest;
    return sm.onAgentMovementComplete(event, 2.0, cfg);
}
StateMachine moving(bool disable_source)
{
    StateMachine    sm;
    LocationRequest request{};
    request.pos_global = { 256320, 256096, 25 };
    auto begin         = sm.beginClientTeleport(request, a, false, HoldGate::None, false, 1., cfg);
    require(begin.send_wire_request_now, "request not dispatched");
    require(finish(sm, 1.1).accepted && sm.phase() == Phase::Moving, "first finish did not enter Moving");
    if (disable_source)
    {
        auto dis = sm.onRegionDisabled(a.instance_id, a.instance_id, 1.2);
        require(dis.kind == DisableRegionActions::Kind::RetireDepartingSource, "source did not retire");
    }
    return sm;
}
int main()
try
{
    std::cout << std::boolalpha;
    for (bool duplicate : { false, true })
    {
        auto sm = moving(true);
        if (duplicate)
            require(finish(sm, 1.3).accepted, "duplicate rejected");
        auto       dead       = sm.onRegionDisabled(b.instance_id, a.instance_id, 1.4);
        const bool disconnect = dead.kind == DisableRegionActions::Kind::ForceDisconnect;
        const bool rollback   = dead.kind == DisableRegionActions::Kind::FailTargetToLiveSource;
        std::cout << "A disabled then B disabled, duplicate_finish=" << duplicate << " force_disconnect=" << disconnect
                  << " rollback_to_live_source=" << rollback << "\n";
        require(disconnect != duplicate && rollback == duplicate, "different double disable behavior");
    }
    {
        auto        sm = moving(true);
        FailedEvent event{};
        event.agent_id_matches = true;
        auto fail              = sm.onTeleportFailed(event, 1.4);
        require(fail.accepted && fail.terminal.has_value(), "failure ignored");
        require(shouldDeferRetirementForAgent(1, 1, false) && !shouldDeferRetirementForAgent(1, 1, true), "retirement disposition changed");
        std::cout << "A disabled then TeleportFailed, idle=" << sm.isIdle() << " force_disconnect=" << fail.terminal->force_disconnect
                  << " ordinary_retirement_deferred=" << shouldDeferRetirementForAgent(1, 1, false)
                  << " overlap_flush_deferred=" << shouldDeferRetirementForAgent(1, 1, true) << "\n";
        require(sm.isIdle() && !fail.terminal->force_disconnect, "different failure behavior");
    }
    {
        auto sm = moving(true);
        auto t  = sm.tick(3600., 0, false, cfg);
        require(t.terminal && t.terminal->force_disconnect, "timeout control failed");
        std::cout << "A disabled then moving timeout, force_disconnect=" << t.terminal->force_disconnect << "\n";
    }
    {
        auto sm    = moving(false);
        auto wrong = movement(sm, a, a);
        require(wrong.kind == MovementActions::Kind::IgnoreInvalidIdentity, "mismatched live handle not ignored");
        auto replaced = movement(sm, a, b2);
        std::cout << "AMC, wrong_live_handle_ignored=true same_handle_new_host_and_instance_committed="
                  << (replaced.kind == MovementActions::Kind::CommitTeleportArrival) << " target_instance=" << sm.targetRegionInstance()
                  << "\n";
        require(replaced.kind == MovementActions::Kind::CommitTeleportArrival && sm.targetRegionInstance() == 3 &&
                    sm.phase() == Phase::Arriving,
                "changed-instance commit differed");
    }
    {
        auto       sm         = moving(false);
        auto       unknown    = movement(sm, a, {});
        const bool disconnect = unknown.kind == MovementActions::Kind::DisconnectInvalidTarget;
        std::cout << "AMC while Moving, missing_target_disconnect=" << disconnect << "\n";
        require(disconnect, "missing-target disposition changed");
    }
    {
        auto sm = moving(false);
        require(movement(sm, a, b).kind == MovementActions::Kind::CommitTeleportArrival, "arrival control failed");
        const bool crossing = movement(sm, b, b).kind == MovementActions::Kind::CommitLoginOrCrossing;
        std::cout << "After valid AMC, duplicate_amc_becomes_crossing=" << crossing << "\n";
        require(crossing, "duplicate arrival behavior differed");
    }
    {
        auto sm = moving(false);
        require(movement(sm, a, b).kind == MovementActions::Kind::CommitTeleportArrival, "arrival control failed");
        auto repeated = finish(sm, 2.1, b);
        std::cout << "After valid AMC, repeated_finish_accepted=" << repeated.accepted
                  << " returned_to_moving=" << (sm.phase() == Phase::Moving) << "\n";
        require(repeated.accepted && sm.phase() == Phase::Moving, "duplicate finish behavior differed");
    }
}
catch (const std::exception& e)
{
    std::cerr << "Core replay diverged: " << e.what() << '\n';
    return 1;
}
