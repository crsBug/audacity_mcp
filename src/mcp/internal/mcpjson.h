/*
* Audacity: A Digital Audio Editor
*/
#pragma once

#include <QJsonValue>

#include "framework/global/types/val.h"

namespace au::mcp {
QJsonValue toJson(const muse::Val& val);
muse::Val toVal(const QJsonValue& json);
}
