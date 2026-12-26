// SPDX-License-Identifier: GPL-3.0-or-later
// How far the head had turned from the pose an application's picture was drawn for, when the picture lit up: what a
// late turn has to put right, and what the wearer sees where there is none. For oqvr-frames; no OpenVR here, so that a
// host test can run it.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace oqvr {

struct Quat
{
	double w, x, y, z;
};

// Metres.
struct Vec
{
	double x, y, z;
};

inline double
distance_mm(const Vec &a, const Vec &b)
{
	const double x = a.x - b.x, y = a.y - b.y, z = a.z - b.z;
	return std::sqrt(x * x + y * y + z * z) * 1e3;
}

inline Vec
place_of(const float m[3][4])
{
	return {m[0][3], m[1][3], m[2][3]};
}

// The rotation part of a 3x4 matrix as OpenVR has it.
inline Quat
quat_of(const float m[3][4])
{
	Quat q;
	q.w = std::sqrt(std::max(0.0, 1.0 + m[0][0] + m[1][1] + m[2][2])) / 2;
	q.x = std::copysign(std::sqrt(std::max(0.0, 1.0 + m[0][0] - m[1][1] - m[2][2])) / 2, m[2][1] - m[1][2]);
	q.y = std::copysign(std::sqrt(std::max(0.0, 1.0 - m[0][0] + m[1][1] - m[2][2])) / 2, m[0][2] - m[2][0]);
	q.z = std::copysign(std::sqrt(std::max(0.0, 1.0 - m[0][0] - m[1][1] + m[2][2])) / 2, m[1][0] - m[0][1]);
	return q;
}

inline double
angle_deg(const Quat &a, const Quat &b)
{
	const double x = a.w * b.x - a.x * b.w - a.y * b.z + a.z * b.y;
	const double y = a.w * b.y + a.x * b.z - a.y * b.w - a.z * b.x;
	const double z = a.w * b.z - a.x * b.y + a.y * b.x - a.z * b.w;
	const double w = a.w * b.w + a.x * b.x + a.y * b.y + a.z * b.z;
	return 2.0 * std::atan2(std::sqrt(x * x + y * y + z * z), std::fabs(w)) * 180.0 / 3.14159265358979323846;
}

// The value the share q of v is not above; 0 for none. Sorts v.
inline double
share(std::vector<double> &v, double q)
{
	if (v.empty()) {
		return 0.0;
	}
	std::sort(v.begin(), v.end());
	return v[std::min(v.size() - 1, (size_t)(q * v.size()))];
}

// The turn from a to b about a's own axes, degrees along each.
inline void
turn_deg(const Quat &a, const Quat &b, double out[3])
{
	double x = a.w * b.x - a.x * b.w - a.y * b.z + a.z * b.y;
	double y = a.w * b.y + a.x * b.z - a.y * b.w - a.z * b.x;
	double z = a.w * b.z - a.x * b.y + a.y * b.x - a.z * b.w;
	const double w = a.w * b.w + a.x * b.x + a.y * b.y + a.z * b.z;
	const double s = std::sqrt(x * x + y * y + z * z);
	const double k = s > 1e-12 ? (w < 0 ? -1 : 1) * 2.0 * std::atan2(s, std::fabs(w)) / s * 180.0 / 3.14159265358979323846 : 0;
	out[0] = x * k, out[1] = y * k, out[2] = z * k;
}

// How long ago the head, turning as from before to now in dt seconds, was where it is in was: ms, negative ahead of it.
inline double
late_ms(const Quat &was, const Quat &before, const Quat &now, double dt)
{
	double v[3], d[3];
	turn_deg(before, now, v);
	turn_deg(was, now, d);
	const double vv = v[0] * v[0] + v[1] * v[1] + v[2] * v[2];
	return (v[0] * d[0] + v[1] * d[1] + v[2] * d[2]) / vv * dt * 1e3;
}

// Where the head was, from samples in the order of their times (seconds).
class HeadTrack
{
public:
	void
	add(double t, const Quat &q, const Vec &p = {})
	{
		if (n_ > 0 && t <= at(n_ - 1).t) {
			return;
		}
		ring_[(first_ + n_) % SIZE] = {t, q, p};
		if (n_ < SIZE) {
			n_++;
		} else {
			first_ = (first_ + 1) % SIZE;
		}
	}

	// False outside the samples and in a gap between them.
	bool
	get(double t, Quat *out, Vec *place = nullptr) const
	{
		if (n_ < 2 || t < at(0).t || t > at(n_ - 1).t) {
			return false;
		}
		uint32_t lo = 0, hi = n_ - 1;
		while (hi - lo > 1) {
			const uint32_t mid = (lo + hi) / 2;
			(at(mid).t <= t ? lo : hi) = mid;
		}
		const Sample &a = at(lo), &b = at(hi);
		if (b.t - a.t > MAX_GAP) {
			return false;
		}
		const double k = (t - a.t) / (b.t - a.t);
		const double s = a.q.w * b.q.w + a.q.x * b.q.x + a.q.y * b.q.y + a.q.z * b.q.z < 0 ? -k : k;
		const Quat q = {(1 - k) * a.q.w + s * b.q.w, (1 - k) * a.q.x + s * b.q.x,
		                (1 - k) * a.q.y + s * b.q.y, (1 - k) * a.q.z + s * b.q.z};
		const double l = std::sqrt(q.w * q.w + q.x * q.x + q.y * q.y + q.z * q.z);
		*out = {q.w / l, q.x / l, q.y / l, q.z / l};
		if (place != nullptr) {
			*place = {a.p.x + k * (b.p.x - a.p.x), a.p.y + k * (b.p.y - a.p.y), a.p.z + k * (b.p.z - a.p.z)};
		}
		return true;
	}

private:
	static constexpr uint32_t SIZE = 512;
	static constexpr double MAX_GAP = 0.05;
	struct Sample
	{
		double t;
		Quat q;
		Vec p;
	};
	const Sample &at(uint32_t i) const { return ring_[(first_ + i) % SIZE]; }
	Sample ring_[SIZE];
	uint32_t first_ = 0, n_ = 0;
};

// One picture: when its frame's vsync was, on the clock of the head's samples, and the pose it was drawn for.
struct PictureRecord
{
	uint32_t index;
	uint32_t presents;
	double vsync_s;
	Quat drawn_for;
	Vec drawn_at = {};
};

/*
 * SteamVR's frame times on our clock. Its frames are numbered on their own, not by the vsync counter, which runs ahead
 * by every vsync without a new frame. The newest frame began at the last vsync or a few before it: a difference that
 * small is one clock. Otherwise the smallest difference seen is taken, which is right or whole refreshes too late.
 */
class FrameClock
{
public:
	// What to add to SteamVR's times, from the last vsync on our clock and the newest frame's time on SteamVR's.
	double
	offset(double vsync_s, double newest_s)
	{
		const double d = vsync_s - newest_s;
		same_ = d > -0.05 && d < 0.5;
		if (!known_ || d < least_ || d > least_ + 1.0) {
			least_ = d;
			known_ = true;
		}
		return same_ ? 0.0 : least_;
	}

	bool same() const { return same_; }

private:
	double least_ = 0;
	bool known_ = false, same_ = false;
};

class PictureTurn
{
public:
	// The settled pictures not seen before (their number above the last call's and at most settled), each at every
	// refresh that showed it.
	void
	add(const PictureRecord *r, uint32_t n, uint32_t settled, double period_s, double vsync_to_light_s,
	    const HeadTrack &head)
	{
		if (settled + 128 < last_) {
			last_ = 0; // another SteamVR: its frames count from the start
		}
		for (uint32_t i = 0; i < n; i++) {
			if (r[i].index <= last_ || r[i].index > settled) {
				continue;
			}
			for (uint32_t k = 0; k < std::min<uint32_t>(r[i].presents, 8); k++) {
				Quat q, before;
				Vec at;
				const double light = r[i].vsync_s + vsync_to_light_s + k * period_s;
				if (!head.get(light, &q, &at)) {
					unknown_++;
					continue;
				}
				deg_.push_back(angle_deg(r[i].drawn_for, q));
				mm_.push_back(distance_mm(r[i].drawn_at, at));
				if (head.get(light - 0.02, &before)) {
					dps_.push_back(angle_deg(before, q) / 0.02);
					if (dps_.back() > MOVING_DPS) {
						late_.push_back(late_ms(r[i].drawn_for, before, q, 0.02));
						// Drawn for the view of the picture before: under a tenth of what the head turned.
						if (k == 0 && before_ == r[i].index - 1 &&
						    angle_deg(drawn_, r[i].drawn_for) < 0.1 * dps_.back() * period_s) {
							same_++;
						}
					}
				}
			}
			before_ = r[i].index;
			drawn_ = r[i].drawn_for;
		}
		last_ = std::max(last_, settled);
	}

	// Whether the pictures' times were on our clock already (FrameClock).
	void
	clock(bool same)
	{
		same_clock_ = same;
	}

	// The window's line (empty without a picture), and a new window.
	std::string
	line(double seconds)
	{
		std::string s;
		if (!deg_.empty()) {
			char b[320];
			snprintf(b, sizeof(b),
			         "pictures: %.1f s: drawn_deg_p50=%.2f drawn_deg_p95=%.2f drawn_deg_max=%.2f drawn_mm_p50=%.1f "
			         "drawn_mm_p95=%.1f head_dps_p50=%.0f head_dps_max=%.0f refreshes=%zu unknown=%u clock=%s",
			         seconds, share(deg_, 0.5), share(deg_, 0.95), share(deg_, 1.0), share(mm_, 0.5),
			         share(mm_, 0.95), share(dps_, 0.5), share(dps_, 1.0), deg_.size(), unknown_,
			         same_clock_ ? "same" : "guessed");
			s = b;
			if (!late_.empty()) {
				snprintf(b, sizeof(b), " drawn_late_ms_p5=%.1f p50=%.1f p95=%.1f moving=%zu same_view=%u",
				         share(late_, 0.05), share(late_, 0.5), share(late_, 0.95), late_.size(), same_);
				s += b;
			}
		} else if (unknown_ > 0) {
			s = "pictures: no angle: the head's samples do not cover them";
		}
		deg_.clear();
		mm_.clear();
		dps_.clear();
		late_.clear();
		unknown_ = same_ = 0;
		return s;
	}

private:
	uint32_t last_ = 0, unknown_ = 0, same_ = 0, before_ = 0;
	Quat drawn_ = {1, 0, 0, 0};
	bool same_clock_ = true;
	static constexpr double MOVING_DPS = 30;
	std::vector<double> deg_, mm_, dps_, late_;
};

// SteamVR's own prediction against what the head then did: whether the velocities and the time of the driver's poses
// mean to SteamVR what the driver means by them. Beside it the same head standing still.
class Forecast
{
public:
	static constexpr double AHEAD_S = 0.045;

	void
	add(double t, const Quat &now, const Quat &foretold, const Vec &at = {}, const Vec &foretold_at = {},
	    bool placed = true)
	{
		asked_++;
		unplaced_ += placed ? 0 : 1;
		if (pending_.size() < 512) {
			pending_.push_back({t + AHEAD_S, now, foretold, at, foretold_at});
		}
	}

	// Takes those the head's samples have reached.
	void
	settle(double now, const HeadTrack &head)
	{
		size_t kept = 0;
		for (const Entry &e : pending_) {
			Quat q;
			Vec p;
			if (head.get(e.t, &q, &p)) {
				off_.push_back(angle_deg(e.foretold, q));
				still_.push_back(angle_deg(e.now, q));
				off_mm_.push_back(distance_mm(e.foretold_at, p));
				still_mm_.push_back(distance_mm(e.at, p));
			} else if (e.t + 0.5 > now) {
				pending_[kept++] = e;
			}
		}
		pending_.resize(kept);
	}

	std::string
	line()
	{
		if (off_.empty()) {
			return "";
		}
		char b[320];
		snprintf(b, sizeof(b),
		         "SteamVR's forecast, %.0f ms: off_deg_p50=%.2f p95=%.2f, a still head's p50=%.2f p95=%.2f; "
		         "off_mm_p50=%.1f p95=%.1f, a still head's p50=%.1f p95=%.1f; no position in %.0f %%",
		         AHEAD_S * 1e3, share(off_, 0.5), share(off_, 0.95), share(still_, 0.5), share(still_, 0.95),
		         share(off_mm_, 0.5), share(off_mm_, 0.95), share(still_mm_, 0.5), share(still_mm_, 0.95),
		         asked_ > 0 ? 100.0 * unplaced_ / asked_ : 0.0);
		off_.clear();
		still_.clear();
		off_mm_.clear();
		still_mm_.clear();
		asked_ = unplaced_ = 0;
		return b;
	}

private:
	struct Entry
	{
		double t;
		Quat now, foretold;
		Vec at, foretold_at;
	};
	std::vector<Entry> pending_;
	std::vector<double> off_, still_, off_mm_, still_mm_;
	uint32_t asked_ = 0, unplaced_ = 0;
};

} // namespace oqvr
