/*
* Audacity: A Digital Audio Editor
*/
#include "noiseprofile.h"

#include "au3-effects/EffectManager.h"
#include "au3-project-rate/ProjectRate.h"
#include "au3-track/Track.h"
#include "au3-wave-track/WaveTrack.h"

#include "framework/global/defer.h"

#include "au3wrap/au3types.h"
#include "au3wrap/internal/wxtypes_convert.h"
#include "effects/builtin_collection/noisereduction/noisereductioneffect.h"

using namespace au::mcp;
using au::effects::NoiseReductionEffect;
using au::effects::NoiseReductionSettings;

bool au::mcp::needsNoiseProfile(const Effect& effect)
{
    return dynamic_cast<const NoiseReductionEffect*>(&effect) != nullptr;
}

bool au::mcp::hasNoiseProfile(const Effect& effect)
{
    const auto* e = dynamic_cast<const NoiseReductionEffect*>(&effect);
    return e && e->mStatistics;
}

QString au::mcp::captureNoiseProfile(Effect& effect, const std::string& effectId, uintptr_t au3Project, double start, double end)
{
    auto* noiseReduction = dynamic_cast<NoiseReductionEffect*>(&effect);
    const EffectSettings* defaults = EffectManager::Get().GetDefaultSettings(
        au::au3::wxFromStdString(effectId), [&effect](const PluginID&) -> EffectSettingsManager* { return &effect; });
    if (!noiseReduction || !defaults) {
        return "This effect has no noise profile.";
    }

    auto& project = *reinterpret_cast<au::au3::Au3Project*>(au3Project);
    effect.mFactory = &WaveTrackFactory::Get(project);
    effect.mProjectRate = ProjectRate::Get(project).GetRate();
    effect.mT0 = start;
    effect.mT1 = end;
    effect.SetTracks(&TrackList::Get(project));
    effect.CountWaveTracks();
    DEFER {
        effect.SetTracks(nullptr);
    };

    const auto instance = std::dynamic_pointer_cast<EffectInstanceEx>(effect.MakeInstance());
    if (!instance || !instance->Init()) {
        return "The noise profile could not be created.";
    }

    EffectSettings settings = *defaults; // the stored settings must not remain in profile mode
    settings.cast<NoiseReductionSettings>()->mDoProfile = true;
    noiseReduction->ResetLastError();
    const bool ok = noiseReduction->Process(*instance, settings);
    const QString error = QString::fromStdString(noiseReduction->GetLastError());
    return ok && error.isEmpty() ? QString() : error.isEmpty() ? "The noise profile could not be created." : error;
}
