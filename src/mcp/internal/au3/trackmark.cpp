/*
* Audacity: A Digital Audio Editor
*/
#include "trackmark.h"

#include "au3-track/Track.h"
#include "au3-xml/XMLAttributeValueView.h"
#include "au3-xml/XMLWriter.h"

using namespace au::mcp;

static const AttachedTrackObjects::RegisteredFactory keyTrackMark {
    [](Track&) -> std::shared_ptr<TrackMark> { return std::make_shared<TrackMark>(); }
};

static constexpr auto RoleAttr = "mcporiginalrole";
static constexpr auto IdAttr = "mcporiginalid";

TrackMark& TrackMark::get(Track& track)
{
    return track.AttachedTrackObjects::Get<TrackMark>(keyTrackMark);
}

const TrackMark& TrackMark::get(const Track& track)
{
    return get(const_cast<Track&>(track));
}

void TrackMark::set(Role role, const std::string& originalId)
{
    m_role = role;
    m_originalId = originalId;
}

void TrackMark::CopyTo(Track& track) const
{
    get(track).set(m_role, m_originalId);
}

void TrackMark::WriteXMLAttributes(XMLWriter& writer) const
{
    if (m_role == Role::None) {
        return;
    }
    writer.WriteAttr(RoleAttr, static_cast<int>(m_role));
    writer.WriteAttr(IdAttr, wxString::FromUTF8(m_originalId));
}

bool TrackMark::HandleXMLAttribute(const std::string_view& attr, const XMLAttributeValueView& valueView)
{
    if (attr == RoleAttr) {
        int value = 0;
        if (valueView.TryGet(value) && value >= 0 && value <= static_cast<int>(Role::Edited)) {
            m_role = static_cast<Role>(value);
        }
        return true;
    }
    if (attr == IdAttr) {
        m_originalId = valueView.ToWString().ToStdString(wxConvUTF8);
        return true;
    }
    return false;
}
