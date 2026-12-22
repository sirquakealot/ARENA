// Exact byte encoding of the movement state and of input commands (section 9).
// Client prediction restarts from the server's state, so it must arrive bit-identical:
// floats and doubles are copied as raw IEEE bits (little-endian targets).

#pragma once

#include "QMoveTypes.h"

#include <cstddef>

namespace QMove
{
	constexpr size_t MaxStateBytes = 256;
	constexpr size_t CmdBytes = 19;

	// bWithDiagnostics = also the debug-overlay fields (jump bonus parts, last normals).
	// Without them the bytes contain exactly what decides the next movement steps.
	QMOVECORE_API size_t WriteState(const PlayerMoveState& State, uint8_t* Out, size_t Capacity, bool bWithDiagnostics = true);
	QMOVECORE_API bool ReadState(PlayerMoveState& State, const uint8_t* In, size_t Size);

	QMOVECORE_API size_t WriteCmd(const UserCmd& Cmd, uint8_t* Out, size_t Capacity);
	QMOVECORE_API bool ReadCmd(UserCmd& Cmd, const uint8_t* In, size_t Size);

	// True if both states lead to the same future movement (diagnostic fields ignored).
	QMOVECORE_API bool SameSimulationState(const PlayerMoveState& A, const PlayerMoveState& B);
}
