/*
* Audacity: A Digital Audio Editor
*/
#pragma once

#include <memory>
#include <string>

#include "au3-track/TrackAttachment.h"

class Track;

namespace au::mcp {
//! Remembers with the track (undo history and project file) whether it is the
//! protected original of some audio or a version that was edited from it.
class TrackMark final : public TrackAttachment
{
public:
    enum class Role {
        None = 0,   // recorded or imported audio that was not edited over MCP yet
        Original,
        Edited
    };

    static TrackMark& get(Track& track);
    static const TrackMark& get(const Track& track);

    void set(Role role, const std::string& originalId);
    Role role() const { return m_role; }
    const std::string& originalId() const { return m_originalId; }

    void CopyTo(Track& track) const override;
    void WriteXMLAttributes(XMLWriter& writer) const override;
    bool HandleXMLAttribute(const std::string_view& attr, const XMLAttributeValueView& valueView) override;

private:
    Role m_role = Role::None;
    std::string m_originalId;
};
}
