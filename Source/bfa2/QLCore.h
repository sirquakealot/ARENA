// Shared constants and conversions between Quake units and Unreal space (section 7.2).

#pragma once

#include "CoreMinimal.h"
#include "Engine/EngineTypes.h"
#include "QMoveTypes.h"

BFA2_API DECLARE_LOG_CATEGORY_EXTERN(LogQL, Log, All);

namespace QL
{
	// 1 Quake unit = 1 inch = 2.54 cm (id's convention). One global constant, never mixed.
	constexpr double UnitScale = 2.54;

	// Fixed simulation and server tick (user requirement: 128 tick, no other rate).
	constexpr double TickRate = 128.0;
	constexpr double TickMs = 1000.0 / TickRate;

	// "PlayerMove" trace channel (DefaultEngine.ini): world geometry, PlayerClip and living players.
	constexpr ECollisionChannel PlayerMoveChannel = ECC_GameTraceChannel1;

	inline FVector ToUE(const QMove::Vec3& V) { return FVector(V.X, V.Y, V.Z) * UnitScale; }
	inline QMove::Vec3 ToQuake(const FVector& V)
	{
		return QMove::Vec3(static_cast<float>(V.X / UnitScale), static_cast<float>(V.Y / UnitScale), static_cast<float>(V.Z / UnitScale));
	}
	inline FVector ToUEDir(const QMove::Vec3& V) { return FVector(V.X, V.Y, V.Z); }
	inline QMove::Vec3 ToQuakeDir(const FVector& V)
	{
		return QMove::Vec3(static_cast<float>(V.X), static_cast<float>(V.Y), static_cast<float>(V.Z));
	}

	// Server clock for lag compensation (ms since the process started). The stamps travel to the clients
	// with every player state and come back in the commands, so only the server's clock matters.
	inline double ServerClockMs()
	{
		static const double Start = FPlatformTime::Seconds();
		return (FPlatformTime::Seconds() - Start) * 1000.0;
	}
	inline uint32 ClockTo16(double Ms) { return static_cast<uint32>(static_cast<uint64>(FMath::Max(Ms, 0.0) * 16.0) & 0xFFFFFFFFull) | 1u; }

	// Center of the player box relative to the Quake origin, and its half size (Quake units).
	inline QMove::Vec3 BoxCenterOffset(float MaxsZ) { return QMove::Vec3(0.f, 0.f, (QMove::Box::MinsZ + MaxsZ) * 0.5f); }
	inline FVector BoxHalfExtentUE(float MaxsZ)
	{
		return FVector(QMove::Box::HalfWidth, QMove::Box::HalfWidth, (MaxsZ - QMove::Box::MinsZ) * 0.5f) * UnitScale;
	}
}
