/*
* Audacity: A Digital Audio Editor
*/
#include "effectdescription.h"

#include "au3-components/EffectAutomationParameters.h"
#include "au3-components/EffectInterface.h"
#include "au3-components/SettingsVisitor.h"
#include "au3-effects/Effect.h"
#include "au3-effects/EffectManager.h"

#include "au3wrap/internal/wxtypes_convert.h"

using namespace au::mcp;

namespace {
QString fromWx(const wxString& s)
{
    return QString::fromStdString(au::au3::wxToStdString(s));
}

class Collector final : public ConstSettingsVisitor
{
public:
    QJsonArray params;

    void Define(bool var, const wxChar* key, bool def, bool, bool, bool) override
    {
        params.append(QJsonObject { { "name", fromWx(key) }, { "type", "boolean" }, { "default", def }, { "current", var } });
    }

    void Define(size_t var, const wxChar* key, int def, int min, int max, int) override
    {
        number("integer", key, double(var), def, min, max);
    }

    void Define(int var, const wxChar* key, int def, int min, int max, int) override
    {
        number("integer", key, var, def, min, max);
    }

    void Define(float var, const wxChar* key, float def, float min, float max, float) override
    {
        number("number", key, var, def, min, max);
    }

    void Define(double var, const wxChar* key, float def, float min, float max, float) override
    {
        number("number", key, var, def, min, max);
    }

    void Define(double var, const wxChar* key, double def, double min, double max, double) override
    {
        number("number", key, var, def, min, max);
    }

    void Define(const wxString& var, const wxChar* key, wxString def, wxString, wxString, wxString) override
    {
        params.append(QJsonObject { { "name", fromWx(key) }, { "type", "string" }, { "default", fromWx(def) }, { "current", fromWx(var) } });
    }

    void DefineEnum(int var, const wxChar* key, int def, const EnumValueSymbol strings[], size_t count) override
    {
        QJsonArray choices;
        for (size_t i = 0; i < count; ++i) {
            choices.append(fromWx(strings[i].Internal()));
        }
        QJsonObject p { { "name", fromWx(key) }, { "type", "string" }, { "choices", choices } };
        if (def >= 0 && size_t(def) < count) {
            p["default"] = choices.at(def);
        }
        if (var >= 0 && size_t(var) < count) {
            p["current"] = choices.at(var);
        }
        params.append(p);
    }

private:
    void number(const char* type, const wxChar* key, double var, double def, double min, double max)
    {
        QJsonObject p { { "name", fromWx(key) }, { "type", type }, { "default", def }, { "current", var } };
        if (min > -1e30) {
            p["min"] = min;
        }
        if (max < 1e30) {
            p["max"] = max;
        }
        params.append(p);
    }
};
}

QJsonArray au::mcp::describeParameters(Effect& effect, const std::string& effectId)
{
    Collector collector;
    EffectSettings* settings = EffectManager::Get().GetDefaultSettings(
        au3::wxFromStdString(effectId), [&effect](const PluginID&) -> EffectSettingsManager* { return &effect; });
    if (settings) {
        static_cast<const Effect&>(effect).VisitSettings(collector, *settings);
    }
    return collector.params;
}

std::string au::mcp::serializeParameters(const QJsonObject& params)
{
    CommandParameters out;
    for (auto it = params.begin(); it != params.end(); ++it) {
        const QJsonValue v = it.value();
        QString text;
        if (v.isBool()) {
            text = v.toBool() ? "1" : "0";
        } else if (v.isDouble()) {
            text = QString::number(v.toDouble(), 'g', 12);
        } else {
            text = v.toString();
        }
        out.Write(au3::wxFromStdString(it.key().toStdString()), au3::wxFromStdString(text.toStdString()));
    }
    wxString result;
    out.GetParameters(result);
    return au3::wxToStdString(result);
}
