// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
namespace llcomposite
{
bool enabled();
bool activate(unsigned program);
// True collects the actual point draws before posing the union of their casters.
bool beginLights(bool mainView);
void prepareLights();
void endLights();
}
