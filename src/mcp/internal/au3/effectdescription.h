/*
* Audacity: A Digital Audio Editor
*/
#pragma once

#include <string>

#include <QJsonArray>
#include <QJsonObject>

class Effect;

namespace au::mcp {
QJsonArray describeParameters(Effect& effect, const std::string& effectId);

//! The text form that effects read their parameters from
std::string serializeParameters(const QJsonObject& params);
}
