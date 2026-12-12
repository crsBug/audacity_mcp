/*
* Audacity: A Digital Audio Editor
*/
#include "mcpjson.h"

#include <cmath>

#include <QJsonArray>
#include <QJsonObject>

using namespace muse;

QJsonValue au::mcp::toJson(const Val& val)
{
    switch (val.type()) {
    case Val::Type::Undefined: return QJsonValue::Null;
    case Val::Type::Bool: return val.toBool();
    case Val::Type::Int: return val.toInt();
    case Val::Type::Int64: return static_cast<qint64>(val.toInt64());
    case Val::Type::Double: return val.toDouble();
    case Val::Type::List: {
        QJsonArray array;
        for (const Val& v : val.toList()) {
            array.append(toJson(v));
        }
        return array;
    }
    case Val::Type::Map: {
        QJsonObject object;
        for (const auto& [key, v] : val.toMap()) {
            object[QString::fromStdString(key)] = toJson(v);
        }
        return object;
    }
    case Val::Type::String:
    case Val::Type::Color:
        break;
    }
    return QString::fromStdString(val.toString());
}

Val au::mcp::toVal(const QJsonValue& json)
{
    switch (json.type()) {
    case QJsonValue::Bool: return Val(json.toBool());
    case QJsonValue::Double: {
        const double d = json.toDouble();
        if (d == std::floor(d) && std::abs(d) < 2147483647.0) {
            return Val(static_cast<int>(d));
        }
        return Val(d);
    }
    case QJsonValue::String: return Val(json.toString().toStdString());
    case QJsonValue::Array: {
        ValList list;
        for (const QJsonValue& v : json.toArray()) {
            list.push_back(toVal(v));
        }
        return Val(list);
    }
    case QJsonValue::Object: {
        ValMap map;
        const QJsonObject object = json.toObject();
        for (auto it = object.begin(); it != object.end(); ++it) {
            map[it.key().toStdString()] = toVal(it.value());
        }
        return Val(map);
    }
    case QJsonValue::Null:
    case QJsonValue::Undefined:
        break;
    }
    return Val();
}
