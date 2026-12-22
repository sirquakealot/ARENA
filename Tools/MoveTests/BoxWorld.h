// Fake collision world for the standalone movement tests: convex brushes made of planes,
// box-swept exactly like the movement expects (fraction, startsolid, allsolid, 0.125 u epsilon).

#pragma once

#include "QMoveTypes.h"

#include <vector>

namespace QTest
{
	using namespace QMove;

	struct Plane
	{
		Vec3 N; // outward normal (unit length)
		float D; // solid side: Dot(N, P) <= D
	};

	struct Brush
	{
		std::vector<Plane> Planes;
		uint32_t ContentsFlags = Contents::Solid;
		uint32_t SurfaceFlags = 0;
		int32_t Entity = EntityWorld;
	};

	class BoxWorld final : public ITraceProvider
	{
	public:
		Brush& AddBox(const Vec3& Min, const Vec3& Max, uint32_t ContentsFlags = Contents::Solid);

		// Wedge rising along +X: bottom at Z0, surface angle AngleDeg, vertical back face at X1.
		Brush& AddRampX(float X0, float X1, float Y0, float Y1, float Z0, float AngleDeg);

		void Trace(TraceResult& Out, const Vec3& Start, const Vec3& End, const Vec3& Mins, const Vec3& Maxs) override;
		uint32_t PointContents(const Vec3& Point) override;

		int TraceCount = 0;

	private:
		std::vector<Brush> Brushes;
	};
}
