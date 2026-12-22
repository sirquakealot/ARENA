// The movement step (section 7.6 / 7.7 / 7.8). Same code on server, client prediction, bots and tests.

#pragma once

#include "QMoveSettings.h"
#include "QMoveTypes.h"

namespace QMove
{
	struct StepOptions
	{
		// Partial-tick view prediction (section 8): runs on a throwaway copy of the state —
		// no events, no velocity snapping, and durations below 1 ms are allowed.
		bool bPartial = false;
	};

	// Runs one movement step of Cmd.Msec() milliseconds (clamped to 1..200 ms).
	QMOVECORE_API void Step(PlayerMoveState& State, const UserCmd& Cmd, const MoveSettings& Settings, ITraceProvider& Trace,
		StepOutput* Out = nullptr, const StepOptions& Options = StepOptions());

	// Runs a command that may be longer than MaxStepMs by splitting it into steps (Quake III Pmove).
	// The repeated pieces use upmove 20 while jump is held, so they cannot trigger a second jump.
	QMOVECORE_API void RunCommand(PlayerMoveState& State, const UserCmd& Cmd, const MoveSettings& Settings, ITraceProvider& Trace,
		StepOutput* Out = nullptr, double MaxStepMs = 66.0);

	// Wish speed scale for a command (section 7.7 CmdScale). bCountJump = include positive upmove.
	QMOVECORE_API float CmdScale(int ForwardMove, int RightMove, int UpMove, float Speed, bool bCountJump);

	// Sets view angles in the state and in the command encoding (spawn, teleport).
	QMOVECORE_API void ForceViewAngles(PlayerMoveState& State, float PitchDeg, float YawDeg);
}
