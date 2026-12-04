// Snapshot interpolation for other players, as Wind Waker HD Online's (net_interp.h) and the
// way recent online games show remote players:
//  - each state is kept with the time its sender sent it (its own clock, sent_ms);
//  - the puppet is shown a little in the past by a jitter buffer: the clock offset (the lowest
//    latency seen, followed slowly) plus one period, half a frame and the jitter (twice its
//    average, or its recent peak), eased so playback only runs a little slower or faster;
//  - between two states a cubic Hermite curve, its tangents from the neighbouring states and
//    limited per channel (Fritsch-Carlson) so a stop or a turn never overshoots; a lost packet
//    leaves a gap the curve crosses smoothly instead of a corner;
//  - a state that comes late: a short extrapolation along the last move (position and
//    rotation) that comes back by itself to the newest state;
//  - no pop when a state arrives: what is shown keeps its offset from the new curve, which
//    fades in about 80 ms (error smoothing). At Sonic's speeds that pop was the visible part;
//  - unlike Wind Waker (TCP: a gap there was a sender standing still), a gap in the sender's
//    clock here is lost packets (a game sends every frame, even standing still): the curve
//    crosses it instead of waiting at the old place and jumping.
// Angles (16-bit turns in 32 bits) are kept unwrapped so the curve goes the shortest way round.
#pragma once
#include <cmath>
#include <cstdint>
namespace recomp::online {
struct PoseSample {
    uint32_t sent_ms{};
    float pos[3]{};
    int32_t rot[3]{};
};

class InterpTrack
{
public:
	static constexpr int SAMPLES = 8;
	static constexpr int CHANNELS = 6;            // position x y z, rotation x y z
	static constexpr double PERIOD = 1.0 / 30.0;  // senders send once per game frame
	static constexpr double MAX_MARGIN = 0.25;    // most the buffer adds on top of the latency
	static constexpr double EXTRAPOLATE = 0.10;   // seconds lost states are guessed through (Wi-Fi drops several in a row)
	static constexpr double ERROR_TAU = 0.08;     // the arrival offset fades with this time constant
	static constexpr double PEAK_FADE = 0.985;    // per state: a late spike counts for about a second at 60 a second
	static constexpr float TELEPORT = 400.0f;     // a jump this far is not slid through

	void reset()
	{
		n = 0;
		hasShown = false;
		for (float& e : error)
			e = 0.0f;
	}

	// arrival: receiver seconds. The sender's millisecond clock wraps; it is
	// unwrapped against the previous state.
	void push(double arrival, const PoseSample& s)
	{
		if (n && arrival - lastArrival > 1.0)
			reset(); // a long silence: start again rather than slide across it
		if (n == 0)
		{
			lastRaw = s.sent_ms;
			sentClock = 0.0;
		}
		else
			sentClock += (int32_t)(s.sent_ms - lastRaw) / 1000.0;
		lastRaw = s.sent_ms;
		double sent = sentClock;
		if (n && sent <= samples[n - 1].t)
			return; // out of order

		float v[CHANNELS];
		for (int c = 0; c < 3; ++c)
		{
			v[c] = s.pos[c];
			// unwrapped next to the previous state (or what is shown)
			float prev = n ? samples[n - 1].v[3 + c] : (hasShown ? shown[3 + c] : 0.0f);
			int16_t delta = (int16_t)(s.rot[c] - (int32_t)std::lround(prev));
			v[3 + c] = n || hasShown ? prev + delta : (float)(int16_t)s.rot[c];
		}

		// a teleport (a respawn, a warp): shown at once, nothing slid nor faded
		bool teleport = n && dist(samples[n - 1].v, v) > TELEPORT;
		if (teleport)
		{
			n = 0;
			for (float& e : error)
				e = 0.0f;
			hasShown = false;
		}

		float before[CHANNELS];
		bool had = n && hasShown;
		if (had)
			curve(lastNow - delay, before);

		double o = arrival - sent;
		if (n == 0 || o < offset)
			offset = o;
		else
			offset += (o - offset) * 0.02;
		double late = o - offset;
		if (n == 0)
			jitter = peak = 0.0;
		jitter += (late - jitter) * (late > jitter ? 0.25 : 0.05);
		peak = late > peak ? late : peak * PEAK_FADE;
		if (n == 0 && !hasShown)
			delay = target();
		lastArrival = arrival;

		Sample next;
		next.t = sent;
		next.state = s;
		for (int c = 0; c < CHANNELS; ++c)
			next.v[c] = v[c];
		add(next);

		if (had)
		{
			// what was shown stays shown: the difference fades in eval
			float after[CHANNELS];
			curve(lastNow - delay, after);
			for (int c = 0; c < CHANNELS; ++c)
				error[c] += before[c] - after[c];
		}
	}

	// The state to show at receiver time now; dt is the frame's length.
	// Returns false until something has arrived.
	bool eval(double now, double dt, PoseSample& out)
	{
		if (n == 0)
			return false;
		double change = target() - delay;
		double most = (change > 0 ? 0.25 : 0.04) * dt; // play at 75% to 104% speed while it adjusts
		delay += std::fmax(-most, std::fmin(most, change));
		lastNow = now;
		double t = now - delay;

		float v[CHANNELS];
		curve(t, v);
		float fade = (float)(1.0 / (1.0 + dt / ERROR_TAU));
		for (int c = 0; c < CHANNELS; ++c)
		{
			error[c] *= fade;
			v[c] += error[c];
			shown[c] = v[c];
		}
		hasShown = true;

		// the rest of the state (animation, status...) from the state at or before t
		int i = 0;
		while (i + 1 < n && samples[i + 1].t <= t)
			++i;
		out = samples[i].state;
		for (int c = 0; c < 3; ++c)
		{
			out.pos[c] = v[c];
			out.rot[c] = (int32_t)std::lround(v[3 + c]) & 0xFFFF;
		}
		return true;
	}

private:
	struct Sample
	{
		double t;
		float v[CHANNELS];
		PoseSample state;
	};

	Sample samples[SAMPLES];
	int n = 0;
	uint32_t lastRaw = 0;
	double sentClock = 0.0;
	double offset = 0.0;  // receiver clock minus sender clock, at the lowest latency seen
	double jitter = 0.0;  // average lateness above that
	double peak = 0.0;    // the recent highest lateness, fading
	double delay = 0.0;   // current playback delay, eased toward target()
	double lastArrival = 0.0;
	double lastNow = 0.0; // the last eval's time: a new state's offset is measured there
	float error[CHANNELS] = {};
	float shown[CHANNELS] = {};
	bool hasShown = false;

	double target() const
	{
		double spread = std::fmax(2.0 * jitter, peak);
		double margin = PERIOD + spread + 0.5 * PERIOD;
		return offset + std::fmin(margin, MAX_MARGIN);
	}

	void add(const Sample& s)
	{
		if (n == SAMPLES)
		{
			for (int i = 1; i < SAMPLES; ++i)
				samples[i - 1] = samples[i];
			--n;
		}
		samples[n++] = s;
	}

	static float dist(const float* a, const float* b)
	{
		float dx = b[0] - a[0], dy = b[1] - a[1], dz = b[2] - a[2];
		return std::sqrt(dx * dx + dy * dy + dz * dz);
	}

	// The tangents of segment [i-1, i] of channel c, limited so it never leaves the trend.
	void tangents(int i, int c, float& m0, float& m1) const
	{
		float p0 = samples[i - 1].v[c], p1 = samples[i].v[c];
		float h = (float)(samples[i].t - samples[i - 1].t);
		float d = h > 0.0f ? (p1 - p0) / h : 0.0f;
		m0 = m1 = d;
		if (i >= 2)
		{
			float hp = (float)(samples[i - 1].t - samples[i - 2].t);
			float dp = hp > 0.0f ? (p0 - samples[i - 2].v[c]) / hp : 0.0f;
			m0 = 0.5f * (dp + d);
		}
		if (i + 1 < n)
		{
			float hn = (float)(samples[i + 1].t - samples[i].t);
			float dn = hn > 0.0f ? (samples[i + 1].v[c] - p1) / hn : 0.0f;
			m1 = 0.5f * (d + dn);
		}
		if (d == 0.0f)
		{
			m0 = m1 = 0.0f;
			return;
		}
		if (m0 * d < 0.0f)
			m0 = 0.0f;
		if (m1 * d < 0.0f)
			m1 = 0.0f;
		float a = m0 / d, b = m1 / d, s = a * a + b * b;
		if (s > 9.0f)
		{
			float tau = 3.0f / std::sqrt(s);
			m0 = tau * a * d;
			m1 = tau * b * d;
		}
	}

	// The curve at sender time t, without the error offset.
	void curve(double t, float* out) const
	{
		if (n == 1 || t <= samples[0].t)
		{
			for (int c = 0; c < CHANNELS; ++c)
				out[c] = samples[0].v[c];
			return;
		}
		for (int i = 1; i < n; ++i)
		{
			if (t > samples[i].t)
				continue;
			double h = samples[i].t - samples[i - 1].t;
			float s = h > 0.0 ? (float)((t - samples[i - 1].t) / h) : 1.0f;
			float s2 = s * s, s3 = s2 * s;
			float h00 = 2.0f * s3 - 3.0f * s2 + 1.0f, h10 = s3 - 2.0f * s2 + s;
			float h01 = -2.0f * s3 + 3.0f * s2, h11 = s3 - s2;
			for (int c = 0; c < CHANNELS; ++c)
			{
				float m0, m1;
				tangents(i, c, m0, m1);
				out[c] = h00 * samples[i - 1].v[c] + h10 * (float)h * m0 + h01 * samples[i].v[c] + h11 * (float)h * m1;
			}
			return;
		}
		// later than the newest (states lost or late): on along the last move, slowing down to a
		// stop at EXTRAPOLATE (e = t (1 - t / 2W), then W / 2). Not back to the newest state as Wind
		// Waker does: at Sonic's speed that ran forward, back, then forward again when states came.
		// A player who stops keeps sending states, so this only guesses through missing ones.
		const Sample& a = samples[n - 2];
		const Sample& b = samples[n - 1];
		double tau = t - b.t, h = b.t - a.t;
		bool move = h > 0.0 && h <= 2.5 * PERIOD;
		double w = std::fmin(tau, EXTRAPOLATE);
		float e = move ? (float)(w * (1.0 - w / (2.0 * EXTRAPOLATE))) : 0.0f;
		for (int c = 0; c < CHANNELS; ++c)
		{
			float vel = move ? (b.v[c] - a.v[c]) / (float)h : 0.0f;
			out[c] = b.v[c] + vel * e;
		}
	}
};

} // namespace recomp::online
