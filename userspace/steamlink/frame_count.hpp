// SPDX-License-Identifier: GPL-3.0-or-later
// Which of an application's frames SteamVR's compositor showed, from its per-frame records: the counting of
// oqvr-frames, without OpenVR, so that a host test can run it.
#pragma once

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <string>

namespace oqvr {

// One frame's record. Times in ms from the vsync the frame was made for, but the pick's from the vsync before it.
struct FrameRecord
{
	uint32_t index;
	uint32_t presents;     // how many refreshes showed it (0: made, never shown)
	uint32_t mispresented; // of them on another vsync than predicted
	float submitted_ms;    // the application's submit
	float pick_ms;         // the compositor starts on a frame (its last present)
};

class MeanMax
{
public:
	void
	add(double v)
	{
		min_ = n_ == 0 ? v : std::min(min_, v);
		max_ = n_ == 0 ? v : std::max(max_, v);
		sum_ += v;
		n_++;
	}
	uint32_t count() const { return n_; }
	double mean() const { return n_ == 0 ? 0.0 : sum_ / n_; }
	double min() const { return min_; }
	double max() const { return max_; }

private:
	uint32_t n_ = 0;
	double sum_ = 0.0, min_ = 0.0, max_ = 0.0;
};

struct FrameCounts
{
	uint32_t made = 0, never = 0, once = 0, more = 0, repeats = 0, off_vsync = 0;
	uint32_t never_run = 0; // the longest run of frames in a row that were never shown
	uint32_t missed = 0;    // records overwritten before they were read
	MeanMax shown_submit, never_submit, pick;
	MeanMax margin; // from a frame's submit to the compositor's pick of it
};

class FrameCounter
{
public:
	// A frame's record still changes while the frame may be presented: only frames this many behind the newest count.
	static constexpr uint32_t SETTLED = 6;

	// The records the compositor holds now, in any order; period_ms the display's. Records seen before are skipped.
	void
	add(const FrameRecord *r, uint32_t n, double period_ms)
	{
		uint32_t newest = 0, oldest = UINT32_MAX;
		for (uint32_t i = 0; i < n; i++) {
			newest = std::max(newest, r[i].index);
			oldest = std::min(oldest, r[i].index);
		}
		if (n == 0 || newest <= SETTLED) {
			return;
		}
		if (newest < last_) { // another SteamVR: its frames count from the start
			last_ = 0;
			run_ = 0;
		}
		const uint32_t settled = newest - SETTLED;
		if (last_ != 0 && oldest > last_ + 1) {
			c_.missed += oldest - last_ - 1;
			run_ = 0;
		}
		// In the order of the frames, for the runs.
		for (uint32_t at = last_; at < settled;) {
			const FrameRecord *next = nullptr;
			for (uint32_t i = 0; i < n; i++) {
				if (r[i].index > at && r[i].index <= settled && (next == nullptr || r[i].index < next->index)) {
					next = &r[i];
				}
			}
			if (next == nullptr) {
				break;
			}
			one(*next, period_ms);
			at = next->index;
		}
		last_ = std::max(last_, settled);
	}

	const FrameCounts &counts() const { return c_; }

	// The window's line (empty without a frame), and a new window.
	std::string
	line(double seconds)
	{
		const FrameCounts c = c_;
		c_ = FrameCounts();
		if (c.made == 0 || seconds <= 0.0) {
			return "";
		}
		char b[640];
		int k = snprintf(b, sizeof(b),
		                 "frames: %.1f s: made %u %.1f/s, shown %u %.1f/s, never shown %u %.1f/s (at most %u in a row), "
		                 "shown again %u %.1f/s, off their vsync %u",
		                 seconds, c.made, c.made / seconds, c.made - c.never, (c.made - c.never) / seconds, c.never,
		                 c.never / seconds, c.never_run, c.repeats, c.repeats / seconds, c.off_vsync);
		std::string s(b, k > 0 ? std::min<size_t>(k, sizeof(b) - 1) : 0);
		auto stat = [&](const char *what, const MeanMax &m) {
			if (m.count() > 0) {
				snprintf(b, sizeof(b), "%s %.2f/%.2f/%.2f", what, m.min(), m.mean(), m.max());
				s += b;
			}
		};
		s += "; ms, min/mean/max:";
		stat(" submit, shown", c.shown_submit);
		stat(", submit, never shown", c.never_submit);
		stat(", pick", c.pick);
		stat(", from submit to pick", c.margin);
		if (c.missed > 0) {
			snprintf(b, sizeof(b), "; %u records missed", c.missed);
			s += b;
		}
		return s;
	}

private:
	void
	one(const FrameRecord &r, double period_ms)
	{
		c_.made++;
		if (r.presents == 0) {
			c_.never++;
			c_.never_run = std::max(c_.never_run, ++run_);
			c_.never_submit.add(r.submitted_ms);
			return;
		}
		run_ = 0;
		c_.shown_submit.add(r.submitted_ms);
		c_.repeats += r.presents - 1;
		if (r.presents > 1) {
			c_.more++;
			return; // the pick on record is a repeat's
		}
		c_.once++;
		if (r.mispresented > 0) {
			c_.off_vsync++;
			return;
		}
		c_.pick.add(r.pick_ms);
		c_.margin.add(r.pick_ms - (r.submitted_ms + period_ms));
	}

	uint32_t last_ = 0, run_ = 0;
	FrameCounts c_;
};

} // namespace oqvr
