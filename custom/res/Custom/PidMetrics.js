.pragma library

/// How well a vehicle follows what the flight controller asks of it, from samples of both.
///
/// The limits are rules of thumb for a multirotor and deliberately careful: telemetry shows slow faults
/// only. Oscillation above half of its rate, and so a D that is too high, cannot be seen here.

const maxLag = 0.4              // s
const minMoves = 4

/// How a mode of the page is judged: the smallest movement that counts (deg/s, deg), and the latest good delay (s)
function limits(angle, yaw) {
    return { threshold: angle ? 5 : 20, delay: angle ? (yaw ? 0.3 : 0.2) : (yaw ? 0.25 : 0.14), centre: angle }
}

function _mean(list) {
    return list.reduce((sum, value) => sum + value, 0) / Math.max(1, list.length)
}
function _median(list) {
    const sorted = list.slice().sort((a, b) => a - b), half = Math.floor(sorted.length / 2)
    return sorted.length % 2 ? sorted[half] : (sorted[half - 1] + sorted[half]) / 2
}

/// The lag in samples at which the response looks most like the target, and how much it does (-1...1)
function _lag(target, response, most) {
    const scores = []
    let best = 0
    for (let lag = 0; lag <= most; lag++) {
        let ab = 0, aa = 0, bb = 0
        for (let i = 0; i + lag < target.length; i++) {
            const a = target[i], b = response[i + lag]
            ab += a * b
            aa += a * a
            bb += b * b
        }
        scores.push(aa > 0 && bb > 0 ? ab / Math.sqrt(aa * bb) : 0)
        if (scores[lag] > scores[best]) {
            best = lag
        }
    }
    let shift = 0
    if (best > 0 && best < most) {
        // The top of the parabola through the best three
        const a = scores[best - 1], b = scores[best], c = scores[best + 1], bend = a - 2 * b + c
        shift = bend < 0 ? (a - c) / 2 / bend : 0
    }
    return { lag: best + shift, score: scores[best] }
}

/// \a target and \a response are sampled every \a interval seconds.
/// Returns { verdict ("none", "still", "unclear", "overshoot", "slow", "good"), moves, overshoot (share, NaN), delay (s, NaN) }.
function evaluate(target, response, interval, limit) {
    const result = { verdict: "none", moves: 0, overshoot: NaN, delay: NaN }
    if (target.length < 1 / interval) {
        return result
    }
    const centre = limit.centre ? _mean(target) : 0
    const a = target.map(value => value - centre), b = response.map(value => value - centre)
    const most = Math.round(maxLag / interval)

    // Each movement: the target beyond the threshold on one side; its peak against the peak of the response
    const ratios = []
    let start = -1
    for (let i = 0; i <= a.length; i++) {
        const inside = i < a.length && Math.abs(a[i]) >= limit.threshold
        if (start >= 0 && (!inside || a[i] * a[start] < 0)) {
            // The response needs its time after the end of the movement
            if (i + most / 2 < a.length && (i - start) * interval >= 0.06) {
                const side = Math.sign(a[start])
                let asked = 0, got = 0
                for (let n = start; n < i; n++) {
                    asked = Math.max(asked, a[n] * side)
                }
                for (let n = start; n < i + most / 2; n++) {
                    got = Math.max(got, b[n] * side)
                }
                ratios.push(got / asked)
            }
            start = -1
        }
        if (start < 0 && inside) {
            start = i
        }
    }
    result.moves = ratios.length
    if (ratios.length < minMoves) {
        result.verdict = "still"
        return result
    }
    const match = _lag(a, b, most)
    if (match.score < 0.6) {
        result.verdict = "unclear"
        return result
    }
    const reach = _median(ratios)
    result.overshoot = Math.max(0, reach - 1)
    result.delay = match.lag * interval
    result.verdict = result.overshoot > 0.2 ? "overshoot"
                   : result.delay > limit.delay || reach < 0.7 ? "slow" : "good"
    return result
}

/// \a angle nearest to \a last, so that a heading does not jump at north
function unwrap(angle, last) {
    return isNaN(last) ? angle : angle + 360 * Math.round((last - angle) / 360)
}

/// 1, 2 or 5 times a power of ten, not above \a value
function niceStep(value) {
    const power = Math.pow(10, Math.floor(Math.log10(value) + 1e-9)), digit = value / power + 1e-9
    return (digit >= 5 ? 5 : digit >= 2 ? 2 : 1) * power
}
