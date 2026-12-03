// SPDX-License-Identifier: MIT
#pragma once

namespace rp_demo::video
{
	class FrameMeter
	{
		struct Sample { unsigned ms, frames; };
		static constexpr unsigned window = 4;
		Sample history[window]{};
		unsigned next = 0, count = 0, last_sample = 0;

	public:
		void reset(unsigned now)
		{
			history[0] = {now, 0};
			next = 1;
			count = 1;
			last_sample = now;
		}

		bool sample(unsigned now, unsigned frames, unsigned &tenths)
		{
			if(now - last_sample < 1000) return false;
			const auto first = history[count == window ? next : 0];
			const auto duration = now - first.ms;
			tenths = ((frames - first.frames) * 10000u + duration / 2) / duration;
			history[next] = {now, frames};
			next = (next + 1) % window;
			if(count < window) ++count;
			last_sample = now;
			return true;
		}
	};
}
