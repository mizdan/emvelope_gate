#pragma once

#include <algorithm>
#include <cmath>

namespace gate
{

/**
    Envelope-controlled gate: level -> envelope follower -> frequency map ->
    square oscillator -> gain. A sample-by-sample port of Engine.process() in
    ../../envelope_gate.py, with no JUCE dependency.

    The prototype computes each 16-sample control step from the samples it is
    about to play, which a zero-latency plugin cannot do. Here every step takes
    effect one step later (0.36 ms at 44.1 kHz); otherwise the two match.

    Tempo sync has no counterpart in the prototype.
*/
class GateEngine
{
public:
    struct Parameters
    {
        double minHz = 1.5, maxHz = 450.0;
        double sensitivity = 2.2;
        double attackMs = 4.0, releaseMs = 350.0;
        double blend = 1.0, curve = 1.0;
        double duty = 0.5, depth = 1.0, smoothing = 0.12;
        bool inverted = true;
        bool retrigger = true;
        bool sync = false;
    };

    static constexpr int controlInterval = 16;
    static constexpr double syncCeilingHz = 20.0;   // above this the gate runs free

    void prepare (double newSampleRate)
    {
        sampleRate = newSampleRate > 0.0 ? newSampleRate : 44100.0;
        updateCoefficients();
        reset();
    }

    void reset()
    {
        envelope = peak = 0.0;
        controlCount = 0;
        phase = 0.0;
        holdRemaining = 0;
        beat = anchor = 0.0;
        division = 0;
        onGrid = false;

        duty.snap (parameters.duty);
        depth.snap (parameters.depth);
        smoothing.snap (parameters.smoothing);

        rampFrom = rampTo = mapFrequency (0.0, parameters);
        updateDivision();
        frequency = onGrid ? gridFrequency() : rampTo;

        lastGate = 0.0;
        declickOffset = 0.0;
        declickRemaining = 0;
        declickPending = startDeclickNext = false;
    }

    void setParameters (const Parameters& p)
    {
        parameters = p;
        updateCoefficients();

        const int ramp = static_cast<int> (0.02 * sampleRate);
        duty.setTarget (p.duty, ramp);
        depth.setTarget (p.depth, ramp);
        smoothing.setTarget (p.smoothing, ramp);
    }

    /** Call once per block. While stopped the beat counter runs on its own. */
    void setTempo (double newBpm) noexcept
    {
        if (newBpm > 0.0)
            bpm = newBpm;
    }

    void setBeatPosition (double hostBeat) noexcept
    {
        anchor += hostBeat - beat;   // a loop or seek must not move the last pick
        beat = hostBeat;
    }

    /** level is the rectified control signal; attack marks a new pick. */
    double nextGain (double level, bool attack) noexcept
    {
        const double d = duty.next();
        const double amount = depth.next();
        const double smooth = smoothing.next();

        const double ramped = rampFrom + (rampTo - rampFrom) * (controlCount + 1) / controlInterval;
        frequency = onGrid ? gridFrequency() : ramped;
        const double increment = frequency / sampleRate;

        if (attack && parameters.retrigger)
        {
            // Open at once and stay open until the envelope has risen. Without
            // the hold, the fast cycles during the rise leave the gate at a
            // random phase that can mute the pick.
            anchor = beat;
            holdRemaining = static_cast<int> (std::min (0.1, 0.025 + 0.003 * parameters.attackMs) * sampleRate);
            startDeclick (0.0005);
        }

        if (holdRemaining > 0)
        {
            phase = 0.5 * d;

            if (--holdRemaining == 0 && onGrid)
                startDeclickNext = true;    // the grid phase takes over here
        }
        else if (onGrid)
        {
            const double cycles = (beat - (parameters.retrigger ? anchor : 0.0)) * std::exp2 (division);
            phase = cycles - std::floor (cycles);
        }
        else
        {
            phase += increment;
            phase -= std::floor (phase);
        }

        // Signed distance to the nearest edge -> trapezoid with edge width w.
        // w never drops below 2 samples, which keeps hard edges from aliasing badly.
        const double s = phase < d ? std::min (phase, d - phase)
                                   : -std::min (phase - d, 1.0 - phase);
        const double w = std::max (0.5 * smooth, 2.0 * increment);
        const double target = std::clamp (0.5 + s / w, 0.0, 1.0);

        // Phase jumps (a pick, a new division) fade from the previous value.
        if (declickPending)
        {
            declickPending = false;
            declickOffset = lastGate - target;
            declickRemaining = declickLength;
        }

        double value = target;

        if (declickRemaining > 0)
        {
            --declickRemaining;
            value = std::clamp (target + declickOffset * declickRemaining / declickLength, 0.0, 1.0);
        }

        lastGate = value;

        if (startDeclickNext)
        {
            startDeclickNext = false;
            startDeclick (gridDeclickSeconds);
        }

        beat += bpm / (60.0 * sampleRate);
        advanceControl (level);

        return 1.0 - amount * (1.0 - value);
    }

    double getEnvelope()  const noexcept { return std::min (envelope, 1.0); }
    double getFrequency() const noexcept { return frequency; }
    double getTempo()     const noexcept { return bpm; }

    /** Envelope (0..1) -> gate frequency. blend: 0 = linear, 1 = exponential. */
    static double mapFrequency (double env, const Parameters& p) noexcept
    {
        const double u = std::pow (std::clamp (p.inverted ? 1.0 - env : env, 0.0, 1.0), p.curve);
        const double exponential = p.minHz * std::pow (p.maxHz / p.minHz, u);
        const double linear = p.minHz + (p.maxHz - p.minHz) * u;
        return linear + p.blend * (exponential - linear);
    }

    /** The straight division nearest hz, as log2 (cycles per beat): 0 = 1/4,
        1 = 1/8, 2 = 1/16, -2 = one bar of 4/4. Never faster than the ceiling. */
    static int nearestDivision (double hz, double tempo) noexcept
    {
        const double beatHz = tempo / 60.0;
        const int highest = static_cast<int> (std::floor (std::log2 (syncCeilingHz / beatHz)));
        return std::clamp (static_cast<int> (std::lround (std::log2 (hz / beatHz))),
                           std::min (-4, highest), highest);
    }

    static double divisionFrequency (int division, double tempo) noexcept
    {
        return tempo / 60.0 * std::exp2 (division);
    }

private:
    /** Linear ramp, so knob moves do not click. */
    struct Ramp
    {
        double value = 0.0, target = 0.0, step = 0.0;
        int remaining = 0;

        void snap (double v) noexcept { value = target = v; remaining = 0; }

        void setTarget (double t, int length) noexcept
        {
            if (t == target)
                return;

            target = t;
            remaining = std::max (1, length);
            step = (target - value) / remaining;
        }

        double next() noexcept
        {
            if (remaining > 0)
                value = --remaining == 0 ? target : value + step;

            return value;
        }
    };

    static constexpr double gridDeclickSeconds = 0.002;

    void updateCoefficients()
    {
        attackCoeff  = std::exp (-controlInterval / (parameters.attackMs  * 1.0e-3 * sampleRate));
        releaseCoeff = std::exp (-controlInterval / (parameters.releaseMs * 1.0e-3 * sampleRate));
    }

    void startDeclick (double seconds) noexcept
    {
        declickPending = true;
        declickLength = std::max (1, static_cast<int> (seconds * sampleRate));
    }

    void advanceControl (double level) noexcept
    {
        peak = std::max (peak, level);

        if (++controlCount < controlInterval)
            return;

        controlCount = 0;
        peak *= parameters.sensitivity;
        envelope = peak + (peak > envelope ? attackCoeff : releaseCoeff) * (envelope - peak);
        peak = 0.0;

        rampFrom = rampTo;
        rampTo = mapFrequency (std::min (envelope, 1.0), parameters);

        const bool wasOnGrid = onGrid;
        const int previous = division;
        updateDivision();

        if (onGrid && holdRemaining == 0 && (! wasOnGrid || previous != division))
            startDeclick (gridDeclickSeconds);
    }

    /** Follows the mapped frequency from division to division. Hysteresis stops envelope
        ripple from flickering between two steps. */
    void updateDivision() noexcept
    {
        const double ceiling = syncCeilingHz * (onGrid ? 1.03 : 1.0 / 1.03);
        const bool wasOnGrid = onGrid;

        onGrid = parameters.sync && rampTo < ceiling;

        if (! onGrid)
            return;

        const int nearest = nearestDivision (rampTo, bpm);
        const double distance = std::abs (std::log2 (rampTo * 60.0 / bpm) - division);

        if (! wasOnGrid || distance > 0.6 || divisionFrequency (division, bpm) > syncCeilingHz)
            division = nearest;
    }

    double gridFrequency() const noexcept { return divisionFrequency (division, bpm); }

    Parameters parameters;
    double sampleRate = 44100.0;

    double attackCoeff = 0.0, releaseCoeff = 0.0;
    double envelope = 0.0, peak = 0.0;
    int controlCount = 0;
    double rampFrom = 1.0, rampTo = 1.0, frequency = 1.0;

    double phase = 0.0;
    int holdRemaining = 0;
    Ramp duty, depth, smoothing;

    double bpm = 120.0, beat = 0.0, anchor = 0.0;
    int division = 0;
    bool onGrid = false;

    double lastGate = 0.0, declickOffset = 0.0;
    int declickRemaining = 0, declickLength = 1;
    bool declickPending = false, startDeclickNext = false;
};

} // namespace gate
