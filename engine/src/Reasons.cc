#include "Reasons.h"

#include <algorithm>

namespace dh {

namespace {

constexpr size_t kPiece = MAVLINK_MSG_STATUSTEXT_FIELD_TEXT_LEN;
constexpr const char *kMissing = "[...]";

} // namespace

Reasons::Reasons(Engine &engine, Check check, std::function<Time()> now) : Reasons(engine, std::move(check), Config(), std::move(now)) {}

Reasons::Reasons(Engine &engine, Check check, Config config, std::function<Time()> now)
    : _engine(engine), _askForChecks(std::move(check)), _config(config), _now(std::move(now))
{
    Engine::Filter filter;
    filter.messageId = MAVLINK_MSG_ID_STATUSTEXT;
    filter.certain = true;
    _listener = _engine.listen(filter, [this](const mavlink_message_t &message, Engine::LinkId) { _received(message); });
}

Reasons::~Reasons()
{
    _engine.unlisten(_listener);
}

int Reasons::watch(uint8_t systemId)
{
    Watch watch;
    watch.systemId = systemId;
    watch.from = _now();
    _watches.emplace(++_last, std::move(watch));
    return _last;
}

void Reasons::refused(int watch, Found found)
{
    const auto it = _watches.find(watch);
    if (it == _watches.end() || it->second.found) {
        return;
    }
    it->second.until = _now() + _config.after;
    it->second.found = std::move(found);
    const auto vehicle = _engine.vehicle(it->second.systemId);
    if (vehicle && vehicle->autopilot == MAV_AUTOPILOT_PX4) {
        _check(watch);                  // what it says by itself is only general
    }
}

void Reasons::drop(int watch)
{
    _watches.erase(watch);
}

void Reasons::_check(int watch)
{
    Watch &asked = _watches.at(watch);
    asked.checked = true;
    asked.checking = true;
    _askForChecks(asked.systemId, [this, watch, alive = std::weak_ptr<bool>(_alive)](bool accepted) {
        if (alive.expired()) {
            return;
        }
        const auto it = _watches.find(watch);
        if (it == _watches.end() || !it->second.checking) {
            return;
        }
        it->second.checking = false;
        // Not accepted, or nobody knows: nothing more will come, but what has come meanwhile counts
        it->second.until = std::max(it->second.until, _now() + (accepted ? _config.after : Duration(0)));
    });
}

void Reasons::tick()
{
    const Time now = _now();
    std::vector<int> silent;
    for (const auto &[id, watch] : _watches) {
        if (watch.found && !watch.checked && now >= watch.until && _reasons(watch).empty()) {
            silent.push_back(id);
        }
    }
    for (const int id : silent) {
        if (_watches.count(id) > 0) {
            _check(id);
        }
    }

    std::vector<std::pair<Found, std::vector<Reason>>> ready;
    for (auto it = _watches.begin(); it != _watches.end();) {
        if (it->second.found && !it->second.checking && now >= it->second.until) {
            ready.emplace_back(std::move(it->second.found), _reasons(it->second));
            it = _watches.erase(it);
        } else {
            ++it;
        }
    }

    Time needed = now - _config.kept;
    for (const auto &[id, watch] : _watches) {
        needed = std::min(needed, watch.from);
    }
    std::erase_if(_texts, [needed](const Text &text) { return text.first < needed; });

    for (const auto &[found, reasons] : ready) {
        found(reasons);
    }
}

void Reasons::_received(const mavlink_message_t &message)
{
    const auto vehicle = _engine.vehicle(message.sysid);
    if (!vehicle || message.compid != vehicle->componentId) {
        return;                         // a camera or a companion computer does not refuse for the autopilot
    }
    mavlink_statustext_t values{};
    mavlink_msg_statustext_decode(&message, &values);
    if (values.severity > MAV_SEVERITY_WARNING) {
        return;
    }
    std::string piece(values.text, std::find(values.text, values.text + kPiece, '\0'));

    if (values.id != 0) {
        const auto same = std::find_if(_texts.rbegin(), _texts.rend(), [&](const Text &text) {
            return text.systemId == message.sysid && text.id == values.id;
        });
        if (same != _texts.rend()) {
            const auto [known, isNew] = same->pieces.emplace(values.chunk_seq, piece);
            if (isNew || known->second == piece) {
                return;
            }
            // Another text with the same number: the vehicle has started anew and counts from the beginning
        }
    }
    Text text;
    text.systemId = message.sysid;
    text.id = values.id;
    text.first = _now();
    text.pieces.emplace(values.id == 0 ? uint8_t(0) : values.chunk_seq, std::move(piece));
    _texts.push_back(std::move(text));
}

std::vector<Reasons::Reason> Reasons::_reasons(const Watch &watch) const
{
    std::vector<Reason> reasons;
    for (const Text &text : _texts) {
        if (text.systemId != watch.systemId || text.first < watch.from || text.first > watch.until) {
            continue;
        }
        Reason reason = _joined(text);
        const bool known = std::any_of(reasons.begin(), reasons.end(), [&](const Reason &other) { return other.text == reason.text; });
        if (!known && !reason.text.empty()) {
            reasons.push_back(std::move(reason));
        }
    }
    return reasons;
}

Reasons::Reason Reasons::_joined(const Text &text)
{
    Reason reason;
    int next = 0;
    for (const auto &[number, piece] : text.pieces) {
        if (number != next) {
            reason.text += kMissing;
            reason.whole = false;
        }
        reason.text += piece;
        next = number + 1;
    }
    // Only a piece that is not full is surely the last one. PX4 sends no empty one after a text of exactly 50 or 100 letters, so
    // that one looks as if its end were lost
    if (text.id != 0 && text.pieces.rbegin()->second.size() == kPiece) {
        reason.text += kMissing;
        reason.whole = false;
    }
    return reason;
}

} // namespace dh
