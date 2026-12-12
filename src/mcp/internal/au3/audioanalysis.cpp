/*
* Audacity: A Digital Audio Editor
*/
#include "audioanalysis.h"

#include <algorithm>
#include <cmath>
#include <vector>

#include <QJsonArray>

#include "au3-math/EBUR128.h"
#include "au3-project/Project.h"
#include "au3-track/Track.h"
#include "au3-wave-track/WaveTrack.h"
#include "au3wrap/internal/domaccessor.h"

namespace {
constexpr double FLOOR_DB = -120.0;

double toDb(double linear)
{
    return linear > 1e-6 ? 20.0 * std::log10(linear) : FLOOR_DB;
}

double round1(double v)
{
    return std::round(v * 10.0) / 10.0;
}

double round3(double v)
{
    return std::round(v * 1000.0) / 1000.0;
}
}

QJsonObject au::mcp::analyzeTrack(uintptr_t au3Project, int64_t trackId, const AnalysisOptions& options)
{
    auto& project = *reinterpret_cast<AudacityProject*>(au3Project);
    const WaveTrack* track = au3::DomAccessor::findWaveTrack(project, ::TrackId(trackId));
    if (!track) {
        return { { "track", trackId }, { "error", "not an audio track" } };
    }

    const double t0 = std::max(track->GetStartTime(), options.start);
    const double t1 = options.end < 0 ? track->GetEndTime() : std::min(track->GetEndTime(), options.end);
    const double rate = track->GetRate();
    if (t1 <= t0 || rate <= 0) {
        return { { "track", trackId }, { "error", "no audio in this range" } };
    }

    const size_t channels = track->NChannels();
    const sampleCount first = track->TimeToLongSamples(t0);
    const long long total = (track->TimeToLongSamples(t1) - first).as_long_long();

    constexpr size_t BLOCK = 65536;
    std::vector<std::vector<float> > data(channels, std::vector<float>(BLOCK));
    std::vector<float*> pointers;
    for (auto& d : data) {
        pointers.push_back(d.data());
    }

    const size_t window = std::max<size_t>(1, static_cast<size_t>(rate * 0.05));
    std::vector<double> windowRms;
    windowRms.reserve(static_cast<size_t>(total / static_cast<long long>(window)) + 1);
    double windowSum = 0.0;
    size_t windowCount = 0;

    const int bucketCount = std::clamp(options.buckets, 0, 2000);
    std::vector<double> bucketPeak(bucketCount, 0.0);

    double peak = 0.0;
    double sum = 0.0;
    double dc = 0.0;
    long long clipped = 0;
    EBUR128 loudness(rate, channels);

    for (long long pos = 0; pos < total;) {
        const size_t len = static_cast<size_t>(std::min<long long>(BLOCK, total - pos));
        track->GetFloats(0, channels, pointers.data(), first + pos, len, false);
        for (size_t i = 0; i < len; ++i) {
            double frame = 0.0;
            double framePeak = 0.0;
            for (size_t ch = 0; ch < channels; ++ch) {
                const float v = data[ch][i];
                const double a = std::abs(v);
                frame += double(v) * v;
                dc += v;
                framePeak = std::max(framePeak, a);
                clipped += a >= 0.9999;
                loudness.ProcessSampleFromChannel(v, ch);
            }
            loudness.NextSample();
            frame /= channels;
            sum += frame;
            peak = std::max(peak, framePeak);
            if (bucketCount) {
                double& b = bucketPeak[static_cast<size_t>((pos + static_cast<long long>(i)) * bucketCount / total)];
                b = std::max(b, framePeak);
            }
            windowSum += frame;
            if (++windowCount == window) {
                windowRms.push_back(std::sqrt(windowSum / window));
                windowSum = 0.0;
                windowCount = 0;
            }
        }
        pos += static_cast<long long>(len);
    }
    if (windowCount > 0) {
        windowRms.push_back(std::sqrt(windowSum / windowCount));
    }

    QJsonArray silences;
    double silentTotal = 0.0;
    int silenceCount = 0;
    const double step = window / rate;
    for (size_t i = 0; i < windowRms.size();) {
        if (toDb(windowRms[i]) >= options.silenceDb) {
            ++i;
            continue;
        }
        size_t j = i;
        while (j < windowRms.size() && toDb(windowRms[j]) < options.silenceDb) {
            ++j;
        }
        const double from = t0 + i * step;
        const double to = std::min(t1, t0 + j * step);
        if (to - from >= options.silenceMin) {
            silentTotal += to - from;
            if (++silenceCount <= 100) {
                silences.append(QJsonArray { round3(from), round3(to) });
            }
        }
        i = j;
    }

    std::vector<double> sorted = windowRms;
    std::sort(sorted.begin(), sorted.end());
    //! NOTE Digital silence says nothing about the noise of the recording
    const auto audible = std::upper_bound(sorted.begin(), sorted.end(), 1e-6);
    const size_t audibleCount = static_cast<size_t>(sorted.end() - audible);
    const double noise = audibleCount ? *(audible + audibleCount / 20) : 0.0;

    QJsonObject result {
        { "track", trackId },
        { "start", round3(t0) },
        { "end", round3(t1) },
        { "channels", int(channels) },
        { "sample_rate", rate },
        { "peak_db", round1(toDb(peak)) },
        { "rms_db", round1(toDb(std::sqrt(sum / total))) },
        { "noise_floor_db", round1(toDb(noise)) },
        { "clipped_samples", clipped },
        { "dc_offset", round3(dc / (double(total) * channels)) },
        { "silence_total", round3(silentTotal) },
        { "silence_count", silenceCount },
        { "silences", silences },
    };
    const double integrated = loudness.IntegrativeLoudness();
    if (integrated > 0) {
        result["loudness_lufs"] = round1(loudness.IntegrativeLoudnessToLUFS(integrated));
    }
    if (bucketCount) {
        QJsonArray levels;
        for (double b : bucketPeak) {
            levels.append(std::round(toDb(b)));
        }
        result["level_peak_db"] = levels;
    }
    return result;
}
