/*
* Audacity: A Digital Audio Editor
*/
#pragma once

#include <memory>
#include <set>
#include <string>
#include <vector>

#include <QStringList>

#include "framework/global/async/asyncable.h"
#include "framework/global/modularity/ioc.h"

#include "context/iglobalcontext.h"
#include "trackedit/iprojecthistory.h"
#include "trackedit/trackedittypes.h"

class AudacityProject;
class Track;
class WaveTrack;

namespace au::mcp {
//! Makes sure that audio which was recorded or imported never gets lost through MCP actions.
//!
//! Instead of predicting what an action will do, the audio content of all tracks that are not
//! derived versions is remembered before the action and compared afterwards. Content that is no
//! longer in the project is put back as a muted "Original" track.
class OriginalGuard : public muse::Contextable, public muse::async::Asyncable
{
    muse::ContextInject<context::IGlobalContext> globalContext { this };
    muse::ContextInject<trackedit::IProjectHistory> projectHistory { this };

public:
    OriginalGuard(const muse::modularity::ContextPtr& ctx)
        : muse::Contextable(ctx) {}

    void init();

    void begin();
    //! Returns messages about what was saved
    QStringList end();

    //! The user changed something; what they removed on purpose is not brought back
    void userChangedProject();

    bool isOriginal(trackedit::TrackId id) const;
    QString role(trackedit::TrackId id) const;
    std::vector<trackedit::TrackId> originals() const;

    //! Tracks that exist now and were not there at begin()
    trackedit::TrackIdList newTracks() const;
    void setFileBacked(const trackedit::TrackIdList& ids);

    //! Audio that exists only in this project and would be lost if the project is discarded
    bool hasAudioWithoutFile() const;

    //! Adds an editable copy of the original that belongs to the given track
    trackedit::TrackId restoreOriginal(trackedit::TrackId id);

private:
    using ClipPrints = std::set<std::string>;

    struct Entry {
        ClipPrints clips;
        trackedit::TrackId trackId = trackedit::INVALID_TRACK;
        std::shared_ptr<Track> snapshot;
        bool fileBacked = false;
    };

    AudacityProject* project() const;
    void clear();
    void onProjectChanged();
    void onRecordingChanged();

    static ClipPrints prints(const WaveTrack& track);
    WaveTrack* findTrack(trackedit::TrackId id) const;
    static std::set<long long> audioBlocks(const WaveTrack& track);
    void normalizeMarks();
    void addCurrentTracks();
    bool isPresent(const Entry& entry) const;
    trackedit::TrackId insertTrack(const std::shared_ptr<Track>& track);
    void removeTrack(WaveTrack& track);

    std::vector<Entry> m_entries;
    std::set<trackedit::TrackId> m_tracksAtBegin;
    std::vector<std::pair<trackedit::TrackId, ClipPrints> > m_editedBeforeRecording;
    bool m_resync = false;
};
}
