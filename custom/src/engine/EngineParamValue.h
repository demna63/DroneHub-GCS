#pragma once

// Only for .cc files that see the headers of the engine (EngineParts.h)
#include "ParamValue.h"

#include <optional>
#include <variant>

#include "ParameterTransfer.h"

/// As ParameterManager::_mavlinkParamUnionToVariant makes them: a Fact compares the values, and one of another kind is another one for it.
/// Never through a text or a double. Empty: a type that ParameterManager does not know
inline std::optional<ParameterTransfer::Value> paramForApp(uint8_t type, const dh::ParamValue &value)
{
    const auto *const number = std::get_if<int64_t>(&value.value);
    switch (type) {
    case MAV_PARAM_TYPE_UINT8:
    case MAV_PARAM_TYPE_UINT16:
    case MAV_PARAM_TYPE_UINT32:
        return number ? std::optional<ParameterTransfer::Value>({type, QVariant(static_cast<quint32>(*number))}) : std::nullopt;
    case MAV_PARAM_TYPE_INT8:
    case MAV_PARAM_TYPE_INT16:
    case MAV_PARAM_TYPE_INT32:
        return number ? std::optional<ParameterTransfer::Value>({type, QVariant(static_cast<qint32>(*number))}) : std::nullopt;
    case MAV_PARAM_TYPE_REAL32:
        return number ? std::nullopt : std::optional<ParameterTransfer::Value>({type, QVariant(std::get<float>(value.value))});
    default:
        return std::nullopt;
    }
}

/// The other way. Empty: ParameterManager gives no such value
inline std::optional<std::variant<int64_t, float>> paramForEngine(const ParameterTransfer::Value &value)
{
    switch (value.value.typeId()) {
    case QMetaType::UInt:
        return int64_t(value.value.toUInt());
    case QMetaType::Int:
        return int64_t(value.value.toInt());
    case QMetaType::Float:
        return value.value.toFloat();
    default:
        return std::nullopt;
    }
}
