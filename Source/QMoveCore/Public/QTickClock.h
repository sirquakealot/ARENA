// Fixed simulation tick driven by a real-time accumulator (section 7.3).
// Rendering is never capped: each frame runs 0..N whole ticks; the leftover time is used only
// for the partial-tick view (section 8).

#pragma once

namespace QMove
{
	class FixedTickClock
	{
	public:
		void SetTickRate(double Hz)
		{
			TickMs = 1000.0 / (Hz > 1.0 ? Hz : 1.0);
		}
		double GetTickMs() const { return TickMs; }
		double GetLeftoverMs() const { return AccumulatedMs; }

		// Adds the elapsed frame time and returns how many whole ticks are due now.
		// After a long hitch, time beyond MaxTicks is dropped instead of being simulated later.
		int Advance(double FrameMs, int MaxTicks = 64)
		{
			AccumulatedMs += FrameMs > 0.0 ? FrameMs : 0.0;
			int Ticks = 0;
			while (AccumulatedMs >= TickMs && Ticks < MaxTicks)
			{
				AccumulatedMs -= TickMs;
				++Ticks;
			}
			if (AccumulatedMs >= TickMs)
			{
				AccumulatedMs = 0.0;
			}
			return Ticks;
		}

		void Reset() { AccumulatedMs = 0.0; }

	private:
		double TickMs = 1000.0 / 128.0;
		double AccumulatedMs = 0.0;
	};
}
