// SPDX-License-Identifier: GPL-3.0-or-later
// Independent characterization only. Success means these behaviors were reproduced.
#include "teleport/teleport_core.h"
#include "teleport/teleport_coords.h"
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string_view>
using namespace vkstorm::teleport;
// Stub only the viewer services. The pinned adapter methods below supply gate decisions.
using F64               = double;
using S32               = int;
using LLNotificationPtr = std::shared_ptr<int>;
#define LL_INFOS(x) std::cerr
#define LL_ENDL     std::endl
struct LLSD
{
    int  value{};
    int& operator[](const char*) { return value; }
};
namespace LLNotificationsUtil
{
int getSelectedOption(const LLSD&, const LLSD& r)
{ return r.value; }
void cancel(const LLNotificationPtr&)
{
}
template<class F>
LLNotificationPtr add(const char*, const LLSD&, const LLSD&, F)
{ return std::make_shared<int>(1); }
} // namespace LLNotificationsUtil
struct
{
    bool getBOOL(const char*) const { return false; }
} gSavedSettings;
namespace LLTimer
{
double now = 1.;
double getTotalSeconds()
{ return now; }
} // namespace LLTimer
namespace LLOutfitCheck
{
#include "limits.inc"
}
namespace RlvActions
{
bool forced;
bool isRlvEnabled()
{ return forced; }
} // namespace RlvActions
namespace RlvUtil
{
bool isForceTp()
{ return RlvActions::forced; }
} // namespace RlvUtil
struct
{
    bool getCanCancelTp() const { return true; }
} gRlvHandler;
namespace LLTrans
{
const char* getString(const char* x)
{ return x; }
} // namespace LLTrans
namespace FSCommon
{
void report_to_nearby_chat(const char*)
{
}
} // namespace FSCommon
struct Window
{
    void    setProgressCancelButtonVisible(bool, const char*) {}
    Window* getWindow() { return this; }
    bool    getMinimized() { return false; }
};
Window  viewer;
Window* gViewerWindow = &viewer;
struct Controller
{
    StateMachine       mCore;
    int                sent{};
    bool               saw_tick{}, saw_terminal{};
    static Controller& instance()
    {
        static Controller c;
        return c;
    }
    Config   buildConfig() const { return {}; }
    HoldGate evaluateActiveHoldGates(bool, bool) const;
    void     resumeHeldTeleport();
#include "held.inc"
    void applyStartResult(const StartResult& r) { sent += int(r.send_wire_request_now); }
    void refreshUiSnapshot(const Config&) {}
    void syncProgressUi(bool) {}
    void tickMainLoop();
    int  currentAttachmentCount() { return 0; }
};
using LLTeleportController = Controller;
struct LLAgent
{
    bool maturity = true;
    bool isMaturityPreferenceSyncedWithServer() const { return maturity; }
    bool hasHeldTeleport();
    void resumeHeldTeleport();
    void teleportCancel() { (void)Controller::instance().mCore.cancelTeleport(LLTimer::now); }
} gAgent;
struct LLAttachmentsMgr
{
    bool   ready = false, mGateHolding = false, mGateForced = false, mGateOverride = false, mGateNoticeShown = false, mGateWarned = false;
    double mGateStart = 0;
    LLNotificationPtr        mGateNotice;
    static LLAttachmentsMgr& instance()
    {
        static LLAttachmentsMgr m;
        return m;
    }
    bool isOutfitReadyForTeleport();
#include "holding.inc"
    int  countOutfitNotReady(bool&) const { return ready ? 0 : 1; }
    void armOutfitCheck(bool, bool) {}
    void endGate();
    bool holdTeleport();
    void gateIdle();
    void onGateNotice(const LLSD&, const LLSD&);
};
#include "gate.inc"
void require(bool ok, const char* text)
{
    if (!ok)
        throw std::runtime_error(text);
}
int main()
try
{
    auto& ctrl = Controller::instance();
    auto& m    = LLAttachmentsMgr::instance();
    auto& sm   = ctrl.mCore;
    std::cout << std::boolalpha;
    for (std::string_view mode : { "ready", "user_override", "forced_timeout", "cancel", "maturity_only" })
    {
        ctrl               = Controller{};
        m                  = LLAttachmentsMgr{};
        gAgent.maturity    = mode != "maturity_only";
        m.ready            = mode == "maturity_only";
        LLTimer::now       = 1.;
        RlvActions::forced = mode == "forced_timeout";
        const RegionIdentity a{ 1, makeRegionHandle(256000, 256000), { 0x0a000001, 13000 } };
        const auto           initial = ctrl.evaluateActiveHoldGates(false, true);
        LocationRequest      request{};
        request.pos_global = { 256320, 256096, 25 };
        const auto r       = sm.beginClientTeleport(request, a, false, initial, RlvActions::forced, 1., {});
        require(!r.send_wire_request_now && sm.isHeldPreSend(), "expected initial hold");
        // Make a ready outfit visible immediately. For overrides, allow the actual
        // gate timeout to expire before advancing to a much later poll.
        LLTimer::now = (mode == "ready" || mode == "maturity_only") ? 2. : 32.;
        if (mode == "ready")
            m.ready = true;
        if (mode == "maturity_only")
        {
            gAgent.maturity = true;
            ctrl.resumeHeldTeleport();
        }
        m.gateIdle();
        if (mode == "user_override" || mode == "cancel")
        {
            require(m.mGateNoticeShown, "timeout notice not raised");
            m.onGateNotice(LLSD{}, LLSD{ mode == "cancel" ? 2 : 1 });
        }
        if (sm.isHeldPreSend())
        {
            ctrl.tickMainLoop();
            LLTimer::now = 3600.;
            m.gateIdle();
            ctrl.tickMainLoop();
        }
        std::cout << mode << " held=" << sm.isHeldPreSend() << " manager_holding=" << m.isGateHolding()
                  << " override_pending=" << m.mGateOverride << " dispatched=" << ctrl.sent << " tick=" << ctrl.saw_tick
                  << " tick_terminal=" << ctrl.saw_terminal;
        if (mode == "cancel")
            require(sm.isIdle() && !m.isGateHolding() && !ctrl.sent, "cancel failed");
        else if (mode == "maturity_only")
            require(!sm.isHeldPreSend() && !m.isGateHolding() && ctrl.sent == 1, "maturity control failed");
        else
        {
            require(m.mGateOverride == (mode != "ready"), "override disposition differed");
            require(sm.isHeldPreSend() && m.isGateHolding() && !ctrl.sent && ctrl.saw_tick && !ctrl.saw_terminal,
                    "hold disposition differed");
            // Counterfactual, after the unchanged run. Force just the manager recheck then process normal resumption.
            const auto checked = ctrl.evaluateActiveHoldGates(false, true);
            require(checked == HoldGate::None, "manager recheck still blocked");
            ctrl.resumeHeldTeleport();
            ctrl.resumeHeldTeleport();
            std::cout << " counterfactual_manager_recheck_dispatches=" << ctrl.sent;
            require(!sm.isHeldPreSend() && !m.isGateHolding() && ctrl.sent == 1, "manager recheck control failed");
        }
        std::cout << "\n";
    }
}
catch (const std::exception& e)
{
    std::cerr << "Gate replay diverged: " << e.what() << '\n';
    return 1;
}
