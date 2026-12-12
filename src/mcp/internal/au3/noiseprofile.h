/*
* Audacity: A Digital Audio Editor
*/
#pragma once

#include <cstdint>
#include <string>

#include <QString>

class Effect;

namespace au::mcp {
//! The noise reduction needs a profile of the noise before it can work
bool needsNoiseProfile(const Effect& effect);
bool hasNoiseProfile(const Effect& effect);

//! Learns the noise from the selected tracks between the two times. Returns an error text or nothing.
QString captureNoiseProfile(Effect& effect, const std::string& effectId, uintptr_t au3Project, double start, double end);
}
