/*
* Audacity: A Digital Audio Editor
*/
#pragma once

#include <cstdint>

#include <QJsonObject>

namespace au::mcp {
struct AnalysisOptions {
    double start = -1.0;    // negative: start of the track
    double end = -1.0;      // negative: end of the track
    int buckets = 40;
    double silenceDb = -50.0;
    double silenceMin = 0.5;
};

QJsonObject analyzeTrack(uintptr_t au3Project, int64_t trackId, const AnalysisOptions& options);
}
