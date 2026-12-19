// SPDX-License-Identifier: GPL-3.0-or-later
// Face index of the closest receiver in each of the six full-detail views.
[shader("fragment")]
uint primitive(uint id : SV_PrimitiveID) : SV_Target {
    return id;
}
