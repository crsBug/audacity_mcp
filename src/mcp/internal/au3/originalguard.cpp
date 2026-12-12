/*
* Audacity: A Digital Audio Editor
*/
#include "originalguard.h"

#include <algorithm>
#include <map>

#include <QCryptographicHash>
#include <QUuid>

#include "au3-mixer/Envelope.h"
#include "au3-project/Project.h"
#include "au3-realtime-effects/RealtimeEffectList.h"
#include "au3-track/Track.h"
#include "au3-wave-track/SampleBlock.h"
#include "au3-wave-track/Sequence.h"
#include "au3-wave-track/WaveClip.h"
#include "au3-wave-track/WaveTrack.h"

#include "au3wrap/internal/domconverter.h"
#include "au3wrap/internal/wxtypes_convert.h"

#include "framework/global/log.h"
#include "framework/global/translation.h"

#include "project/iaudacityproject.h"
#include "trackedit/itrackeditproject.h"

#include "trackmark.h"

using namespace au::mcp;
using au::trackedit::Clip;
using au::trackedit::TrackIdList;
using au::trackedit::INVALID_TRACK;
using Id = au::trackedit::TrackId;
using Role = TrackMark::Role;

void OriginalGuard::init()
{
    globalContext()->currentProjectChanged().onNotify(this, [this]() { onProjectChanged(); });
    globalContext()->isRecordingChanged().onNotify(this, [this]() { onRecordingChanged(); });
    onProjectChanged();
}

void OriginalGuard::onProjectChanged()
{
    clear();
    if (auto prj = globalContext()->currentProject()) {
        //! NOTE The snapshots refer to audio blocks of the project file, release them before it is closed
        prj->aboutCloseBegin().onNotify(this, [this]() { clear(); });
        //! NOTE Saving under another name moves the audio to another file
        prj->pathChanged().onNotify(this, [this]() { m_resync = true; });
    }
}

void OriginalGuard::onRecordingChanged()
{
    AudacityProject* p = project();
    if (!p) {
        return;
    }

    if (globalContext()->isRecording()) {
        m_editedBeforeRecording.clear();
        for (const WaveTrack* t : ::TrackList::Get(*p).Any<const WaveTrack>()) {
            if (TrackMark::get(*t).role() == Role::Edited) {
                m_editedBeforeRecording.emplace_back(t->GetId(), prints(*t));
            }
        }
        return;
    }

    //! NOTE An edited track that got a new recording contains audio that has no original yet
    for (const auto& [id, before] : m_editedBeforeRecording) {
        WaveTrack* t = findTrack(id);
        if (t && prints(*t) != before) {
            TrackMark::get(*t).set(Role::None, {});
        }
    }
    m_editedBeforeRecording.clear();
}

void OriginalGuard::clear()
{
    m_entries.clear();
    m_tracksAtBegin.clear();
    m_editedBeforeRecording.clear();
    m_resync = false;
}

void OriginalGuard::userChangedProject()
{
    m_resync = true;
}

AudacityProject* OriginalGuard::project() const
{
    const auto prj = globalContext()->currentProject();
    return prj ? reinterpret_cast<AudacityProject*>(prj->au3ProjectPtr()) : nullptr;
}

OriginalGuard::ClipPrints OriginalGuard::prints(const WaveTrack& track)
{
    ClipPrints result;
    for (const auto& clip : track.Intervals()) {
        QCryptographicHash hash(QCryptographicHash::Sha1);
        const auto add = [&hash](double v) {
            hash.addData(QByteArrayView(reinterpret_cast<const char*>(&v), sizeof(v)));
        };

        add(clip->GetPlayStartTime());
        add(clip->GetPlayEndTime());
        add(clip->GetTrimLeft());
        add(clip->GetStretchRatio());
        add(clip->GetCentShift());
        add(clip->GetRate());
        add(static_cast<double>(clip->NChannels()));
        for (size_t ch = 0; ch < clip->NChannels(); ++ch) {
            for (const SeqBlock& block : *clip->GetSequenceBlockArray(ch)) {
                add(block.start.as_double());
                add(static_cast<double>(block.sb ? block.sb->GetBlockID() : 0));
            }
        }
        const Envelope& envelope = clip->GetEnvelope();
        for (size_t i = 0; i < envelope.GetNumberOfPoints(); ++i) {
            add(envelope[static_cast<int>(i)].GetT());
            add(envelope[static_cast<int>(i)].GetVal());
        }
        result.insert(hash.result().toStdString());
    }
    return result;
}

WaveTrack* OriginalGuard::findTrack(Id id) const
{
    AudacityProject* p = project();
    if (!p) {
        return nullptr;
    }
    for (WaveTrack* t : ::TrackList::Get(*p).Any<WaveTrack>()) {
        if (static_cast<Id>(t->GetId()) == id) {
            return t;
        }
    }
    return nullptr;
}

std::set<long long> OriginalGuard::audioBlocks(const WaveTrack& track)
{
    std::set<long long> result;
    for (const auto& clip : track.Intervals()) {
        for (size_t ch = 0; ch < clip->NChannels(); ++ch) {
            for (const SeqBlock& block : *clip->GetSequenceBlockArray(ch)) {
                if (block.sb && block.sb->GetBlockID() > 0) { // others are silence
                    result.insert(block.sb->GetBlockID());
                }
            }
        }
    }
    return result;
}

void OriginalGuard::normalizeMarks()
{
    std::map<std::string, std::set<long long> > originals;

    for (WaveTrack* t : ::TrackList::Get(*project()).Any<WaveTrack>()) {
        TrackMark& mark = TrackMark::get(*t);
        if (mark.role() != Role::Original) {
            continue;
        }
        if (originals.count(mark.originalId())) {
            mark.set(Role::Edited, mark.originalId()); // a copy of an original is free to edit
        } else {
            originals.emplace(mark.originalId(), audioBlocks(*t));
        }
    }

    for (WaveTrack* t : ::TrackList::Get(*project()).Any<WaveTrack>()) {
        TrackMark& mark = TrackMark::get(*t);
        if (mark.role() == Role::Edited && !originals.count(mark.originalId())) {
            //! NOTE Its original was removed by the user, so the present state counts as original
            mark.set(Role::None, {});
        }
        if (mark.role() == Role::None) {
            //! NOTE e.g. one channel of a split stereo track
            const std::set<long long> blocks = audioBlocks(*t);
            for (const auto& [id, all] : originals) {
                if (!blocks.empty() && std::includes(all.begin(), all.end(), blocks.begin(), blocks.end())) {
                    mark.set(Role::Edited, id);
                    break;
                }
            }
        }
    }
}

void OriginalGuard::addCurrentTracks()
{
    AudacityProject* p = project();
    IF_ASSERT_FAILED(p) {
        return;
    }

    normalizeMarks();

    for (WaveTrack* t : ::TrackList::Get(*p).Any<WaveTrack>()) {
        if (TrackMark::get(*t).role() == Role::Edited) {
            continue;
        }

        ClipPrints clips = prints(*t);
        if (clips.empty()) {
            continue;
        }
        const Id id = t->GetId();
        const bool known = std::any_of(m_entries.begin(), m_entries.end(), [&](const Entry& e) {
            return e.trackId == id && e.clips == clips;
        });
        if (!known) {
            m_entries.push_back({ std::move(clips), id, t->Duplicate(), false });
        }
    }
}

void OriginalGuard::begin()
{
    m_tracksAtBegin.clear();
    AudacityProject* p = project();
    if (!p || globalContext()->isRecording()) {
        return;
    }

    if (m_resync) {
        //! NOTE Keep the knowledge which audio also exists as a file
        std::vector<std::pair<Id, ClipPrints> > fileBacked;
        for (const Entry& e : m_entries) {
            if (e.fileBacked) {
                fileBacked.emplace_back(e.trackId, e.clips);
            }
        }
        m_entries.clear();
        m_resync = false;
        addCurrentTracks();
        for (Entry& e : m_entries) {
            e.fileBacked = std::any_of(fileBacked.begin(), fileBacked.end(), [&e](const auto& f) {
                return f.first == e.trackId && f.second == e.clips;
            });
        }
    } else {
        addCurrentTracks();
    }

    for (const WaveTrack* t : ::TrackList::Get(*p).Any<const WaveTrack>()) {
        m_tracksAtBegin.insert(t->GetId());
    }

    const auto prj = globalContext()->currentProject();
    if (!prj->isNewlyCreated() && !prj->hasUnsavedChanges()) {
        for (Entry& e : m_entries) { // the saved project contains everything
            e.fileBacked = true;
        }
    }
}

bool OriginalGuard::isPresent(const Entry& entry) const
{
    for (const WaveTrack* t : ::TrackList::Get(*project()).Any<const WaveTrack>()) {
        if (TrackMark::get(*t).role() == Role::Edited) {
            continue;
        }
        const ClipPrints clips = prints(*t);
        if (std::includes(clips.begin(), clips.end(), entry.clips.begin(), entry.clips.end())) {
            return true;
        }
    }
    return false;
}

Id OriginalGuard::insertTrack(const std::shared_ptr<Track>& track)
{
    auto& tracks = ::TrackList::Get(*project());
    const auto prj = globalContext()->currentTrackeditProject();

    RealtimeEffectList::Get(*track).Clear();
    ::TrackList::AssignUniqueId(track);
    tracks.Add(track, ::TrackList::DoAssignId::Yes);

    prj->notifyAboutTrackInserted(au3::DomConverter::track(track.get()), static_cast<int>(tracks.Size()) - 1);
    for (const Clip& clip : prj->clipList(track->GetId())) {
        prj->notifyAboutClipAdded(clip);
    }
    return track->GetId();
}

void OriginalGuard::removeTrack(WaveTrack& track)
{
    const auto domTrack = au3::DomConverter::track(&track);
    ::TrackList::Get(*project()).Remove(track);
    globalContext()->currentTrackeditProject()->notifyAboutTrackRemoved(domTrack);
}

QStringList OriginalGuard::end()
{
    QStringList messages;
    AudacityProject* p = project();
    if (!p || globalContext()->isRecording() || projectHistory()->interactionOngoing()) {
        return messages;
    }
    if (m_resync) {
        return messages; // begin() starts anew
    }

    //! NOTE Tracks with more clips first: an older state of the same track is usually part of it
    std::stable_sort(m_entries.begin(), m_entries.end(), [](const Entry& a, const Entry& b) {
        return a.clips.size() > b.clips.size();
    });

    const QString prefix = muse::qtrc("mcp", "Original – %1");
    bool changed = false;

    for (auto it = m_entries.begin(); it != m_entries.end();) {
        Entry& entry = *it;
        if (isPresent(entry)) {
            ++it;
            continue;
        }

        const TrackMark& oldMark = TrackMark::get(*entry.snapshot);
        const bool wasOriginal = oldMark.role() == Role::Original;
        WaveTrack* current = findTrack(entry.trackId);

        if (entry.fileBacked && !wasOriginal && !current && projectHistory()->redoAvailable()) {
            //! NOTE Undone import. The file still exists.
            it = m_entries.erase(it);
            continue;
        }

        const std::string originalId = wasOriginal ? oldMark.originalId()
                                       : QUuid::createUuid().toString(QUuid::WithoutBraces).toStdString();

        std::shared_ptr<Track> copy = entry.snapshot->Duplicate();
        TrackMark::get(*copy).set(Role::Original, originalId);
        const QString name = QString::fromStdString(au3::wxToStdString(copy->GetName()));
        if (!wasOriginal) {
            copy->SetName(au3::wxFromStdString(prefix.arg(name).toStdString()));
        }
        if (auto* wave = dynamic_cast<WaveTrack*>(copy.get())) {
            wave->SetMute(true);
            wave->SetSolo(false);
        }
        copy->SetSelected(false);

        if (current) {
            if (wasOriginal) {
                removeTrack(*current);
                current = nullptr;
            } else {
                TrackMark::get(*current).set(Role::Edited, originalId);
            }
        }

        const Id newId = insertTrack(copy);
        LOGI() << "kept original audio as track " << newId;
        messages << (wasOriginal
                     ? QString("The protected original '%1' had been changed or removed; it was put back as track %2.").arg(name).arg(newId)
                     : QString("The unedited audio of '%1' is kept as muted track %2 ('%3').").arg(name).arg(newId).arg(prefix.arg(name)));

        entry.trackId = newId;
        entry.snapshot = copy->Duplicate();
        TrackMark::get(*entry.snapshot).set(Role::Original, originalId);
        changed = true;
        ++it;
    }

    if (changed) {
        normalizeMarks();
        //! NOTE Belongs to the same undo step as the action itself
        projectHistory()->modifyState(true);
        projectHistory()->markUnsaved();
    }

    return messages;
}

bool OriginalGuard::isOriginal(Id id) const
{
    const WaveTrack* t = findTrack(id);
    return t && TrackMark::get(*t).role() == Role::Original;
}

QString OriginalGuard::role(Id id) const
{
    const WaveTrack* t = findTrack(id);
    if (!t) {
        return {};
    }
    switch (TrackMark::get(*t).role()) {
    case Role::Original: return "original";
    case Role::Edited: return "edited";
    case Role::None: break;
    }
    return "untouched";
}

std::vector<Id> OriginalGuard::originals() const
{
    std::vector<Id> result;
    if (AudacityProject* p = project()) {
        for (const WaveTrack* t : ::TrackList::Get(*p).Any<const WaveTrack>()) {
            if (TrackMark::get(*t).role() == Role::Original) {
                result.push_back(t->GetId());
            }
        }
    }
    return result;
}

TrackIdList OriginalGuard::newTracks() const
{
    TrackIdList result;
    if (AudacityProject* p = project()) {
        for (const WaveTrack* t : ::TrackList::Get(*p).Any<const WaveTrack>()) {
            if (!m_tracksAtBegin.count(t->GetId())) {
                result.push_back(t->GetId());
            }
        }
    }
    return result;
}

void OriginalGuard::setFileBacked(const TrackIdList& ids)
{
    addCurrentTracks();
    for (Entry& e : m_entries) {
        if (std::find(ids.begin(), ids.end(), e.trackId) != ids.end()) {
            e.fileBacked = true;
        }
    }
}

bool OriginalGuard::hasAudioWithoutFile() const
{
    AudacityProject* p = project();
    if (!p) {
        return false;
    }
    if (globalContext()->isRecording()) {
        return true;
    }
    for (const WaveTrack* t : ::TrackList::Get(*p).Any<const WaveTrack>()) {
        if (TrackMark::get(*t).role() == Role::Edited) {
            continue;
        }
        const ClipPrints clips = prints(*t);
        const bool backed = clips.empty() || std::any_of(m_entries.begin(), m_entries.end(), [&clips](const Entry& e) {
            return e.fileBacked && std::includes(e.clips.begin(), e.clips.end(), clips.begin(), clips.end());
        });
        if (!backed) {
            return true;
        }
    }
    return false;
}

Id OriginalGuard::restoreOriginal(Id id)
{
    const WaveTrack* track = findTrack(id);
    if (!track || TrackMark::get(*track).role() == Role::None) {
        return INVALID_TRACK;
    }
    const std::string originalId = TrackMark::get(*track).originalId();

    for (WaveTrack* t : ::TrackList::Get(*project()).Any<WaveTrack>()) {
        const TrackMark& mark = TrackMark::get(*t);
        if (mark.role() != Role::Original || mark.originalId() != originalId) {
            continue;
        }
        std::shared_ptr<Track> copy = t->Duplicate();
        TrackMark::get(*copy).set(Role::Edited, originalId);
        QString name = QString::fromStdString(au3::wxToStdString(copy->GetName()));
        const QString prefix = muse::qtrc("mcp", "Original – %1").arg(QString());
        if (name.startsWith(prefix)) {
            name = name.mid(prefix.size());
        }
        copy->SetName(au3::wxFromStdString(name.toStdString()));
        if (auto* wave = dynamic_cast<WaveTrack*>(copy.get())) {
            wave->SetMute(false);
        }
        const Id newId = insertTrack(copy);
        projectHistory()->pushHistoryState(muse::trc("mcp", "Restored original audio"), muse::trc("mcp", "Restore original"));
        return newId;
    }
    return INVALID_TRACK;
}
