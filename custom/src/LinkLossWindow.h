#pragma once

#include <QtCore/QList>
#include <QtCore/QtNumeric>

#include <algorithm>

namespace DroneHub {

/// Share of MAVLink messages lost over the last seconds, from the running totals of the connection.
/// The percentage that QGC keeps covers the whole connection: it goes on showing a bad start for minutes
/// and hides a link that has just become bad.
///
/// No QGC dependency (custom/test/tst_LinkLossWindow.cc). At most kSeconds + 1 samples are kept.
class LinkLossWindow
{
public:
    static constexpr int kSeconds = 5;          ///< one sample a second
    static constexpr qint64 kMinimum = 20;      ///< fewer messages say nothing

    void reset() { _samples.clear(); }

    /// Totals since the start of the connection. Call once a second.
    void add(qint64 received, qint64 lost)
    {
        // The counters start again when the link does
        if (!_samples.isEmpty() && (received < _samples.last().received || lost < _samples.last().lost)) {
            _samples.clear();
        }
        _samples.append({ received, lost });
        if (_samples.count() > kSeconds + 1) {
            _samples.removeFirst();
        }
    }

    /// 0...100, NaN while there is too little to judge
    double percent() const
    {
        if (_samples.isEmpty()) {
            return qQNaN();
        }
        const qint64 lost = _samples.last().lost - _samples.first().lost;
        const qint64 total = _samples.last().received - _samples.first().received + lost;
        return total >= kMinimum ? std::min(100., static_cast<double>(lost) * 100. / static_cast<double>(total)) : qQNaN();
    }

private:
    struct Sample {
        qint64 received;
        qint64 lost;
    };
    QList<Sample> _samples;
};

} // namespace DroneHub
