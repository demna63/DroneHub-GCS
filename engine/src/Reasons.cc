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
    const Check ask = _askForChecks;            // it may end this object
    ask(asked.systemId, [this, watch, alive = std::weak_ptr<bool>(_alive)](bool accepted) {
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
    const std::weak_ptr<bool> alive = _alive;
    Time needed = now - _config.kept;
    std::vector<int> watches;
    for (const auto &[id, watch] : _watches) {
        needed = std::min(needed, watch.from);
        watches.push_back(id);
    }
    std::erase_if(_texts, [needed](const Text &text) { return text.first < needed; });

    // Who is asked or told may drop any other one, or end this object
    for (const int id : watches) {
        const auto it = _watches.find(id);
        if (it != _watches.end() && _over(it->second, now) && !it->second.checked && _reasons(it->second).empty()) {
            _check(id);
            if (alive.expired()) {
                return;
            }
        }
    }
    for (const int id : watches) {
        const auto it = _watches.find(id);
        if (it == _watches.end() || !_over(it->second, now)) {
            continue;
        }
        std::vector<Reason> reasons = _reasons(it->second);
        if (it->second.missed) {
            reasons.resize(std::min(reasons.size(), _config.mostTexts - 1));
            reasons.push_back({kMissing, false});
        }
        const Found found = std::move(it->second.found);
        _watches.erase(it);
        found(reasons);
        if (alive.expired()) {
            return;
        }
    }
}

bool Reasons::_hasRoom(uint8_t systemId)
{
    const auto ofIt = [systemId](const Text &text) { return text.systemId == systemId; };
    if (size_t(std::count_if(_texts.begin(), _texts.end(), ofIt)) < _config.mostTexts) {
        return true;
    }
    const auto oldest = std::find_if(_texts.begin(), _texts.end(), ofIt);
    for (const auto &[id, watch] : _watches) {
        if (watch.systemId == systemId && oldest->first >= watch.from) {
            return false;
        }
    }
    _texts.erase(oldest);
    return true;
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

    // PX4 numbers every text, and begins with 0 when it starts. Others say with 0 that there are no more pieces
    const bool numbered = values.id != 0 || vehicle->autopilot == MAV_AUTOPILOT_PX4;
    if (numbered) {
        const auto same = std::find_if(_texts.rbegin(), _texts.rend(), [&](const Text &text) {
            return text.numbered && text.systemId == message.sysid && text.id == values.id;
        });
        if (same != _texts.rend()) {
            const auto [known, isNew] = same->pieces.emplace(values.chunk_seq, piece);
            if (isNew || known->second == piece) {
                return;
            }
            // Another text with the same number: the vehicle has started anew and counts from the beginning
        }
    }
    if (!_hasRoom(message.sysid)) {
        for (auto &[id, watch] : _watches) {
            watch.missed = watch.missed || (watch.systemId == message.sysid && (!watch.found || watch.checking || _now() <= watch.until));
        }
        return;
    }
    Text text;
    text.systemId = message.sysid;
    text.id = values.id;
    text.numbered = numbered;
    text.first = _now();
    text.pieces.emplace(numbered ? values.chunk_seq : uint8_t(0), std::move(piece));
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
    if (text.numbered && text.pieces.rbegin()->second.size() == kPiece) {
        reason.text += kMissing;
        reason.whole = false;
    }
    return reason;
}

} // namespace dh
