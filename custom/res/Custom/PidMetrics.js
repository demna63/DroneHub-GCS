.pragma library

/// How well a vehicle follows what the flight controller asks of it, from samples of both.
///
/// The limits are rules of thumb for a multirotor and deliberately careful: telemetry shows slow faults
/// only. Oscillation above half of its rate, and so a D that is too high, cannot be seen here.

const minMoves = 4

/// How a mode of the page is judged: the smallest movement that counts (deg/s, deg), the latest good delay (s),
/// and the longest delay that is looked for (s)
function limits(angle, yaw, lag = 0.4) {
    return { threshold: angle ? 5 : 20, delay: angle ? (yaw ? 0.3 : 0.2) : (yaw ? 0.25 : 0.14), centre: angle, lag: lag }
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
    const most = Math.round(limit.lag / interval)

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

/// The measured points of \a list between the samples \a from and \a end, in runs without NaN: [{ x, y }].
/// A message stays for some samples until the next one: only its arrival is a point, so that a line can be drawn through
/// them instead of stairs. A value held for longer is a real step and keeps its corner.
function knots(list, from, end) {
    const held = 8, ramp = 2, runs = []
    let run = null, last = 0, arrived = 0
    const close = at => {
        if (run && run.x[run.x.length - 1] < at) {
            run.x.push(at)
            run.y.push(last)
        }
        run = null
    }
    for (let i = from; i < end; i++) {
        const value = list[i]
        if (isNaN(value)) {
            close(i - 1)
            continue
        }
        if (run && value === last) {
            continue
        }
        if (!run) {
            run = { x: [], y: [] }
            runs.push(run)
        } else if (i - arrived > held) {
            run.x.push(i - ramp)
            run.y.push(last)
        }
        run.x.push(i)
        run.y.push(value)
        last = value
        arrived = i
    }
    close(end - 1)
    return runs
}

/// The smooth line through knots() at the \a places, which grow; NaN where there is none. Monotone cubic (Fritsch and
/// Carlson): it goes through every point and never beyond its neighbours, so that it shows no overshoot that was not measured.
function smooth(runs, places) {
    const result = []
    let r = 0, k = 0, slopes = null
    for (const place of places) {
        while (r < runs.length && place > runs[r].x[runs[r].x.length - 1]) {
            r++
            k = 0
            slopes = null
        }
        if (r === runs.length || place < runs[r].x[0]) {
            result.push(NaN)
            continue
        }
        const x = runs[r].x, y = runs[r].y
        if (x.length === 1) {
            result.push(y[0])
            continue
        }
        if (!slopes) {
            slopes = _slopes(x, y)
        }
        while (k < x.length - 2 && place > x[k + 1]) {
            k++
        }
        const h = x[k + 1] - x[k], t = (place - x[k]) / h, u = 1 - t
        result.push((1 + 2 * t) * u * u * y[k] + t * u * u * h * slopes[k] + t * t * (3 - 2 * t) * y[k + 1] - t * t * u * h * slopes[k + 1])
    }
    return result
}

function _slopes(x, y) {
    const last = x.length - 1, slopes = [0]
    for (let i = 1; i < last; i++) {
        const before = x[i] - x[i - 1], after = x[i + 1] - x[i]
        const rise = (y[i] - y[i - 1]) / before, next = (y[i + 1] - y[i]) / after
        // Level at a peak; else the harmonic mean, which keeps the line between the points
        slopes.push(rise * next <= 0 ? 0 : 3 * (before + after) / ((2 * after + before) / rise + (after + 2 * before) / next))
    }
    slopes.push(0)
    return slopes
}
