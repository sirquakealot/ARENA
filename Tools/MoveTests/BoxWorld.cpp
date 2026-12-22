#include "BoxWorld.h"

#include <algorithm>
#include <cmath>

namespace QTest
{
	Brush& BoxWorld::AddBox(const Vec3& Min, const Vec3& Max, uint32_t ContentsFlags)
	{
		Brush B;
		B.ContentsFlags = ContentsFlags;
		B.Planes = {
			{ Vec3(1, 0, 0), Max.X }, { Vec3(-1, 0, 0), -Min.X },
			{ Vec3(0, 1, 0), Max.Y }, { Vec3(0, -1, 0), -Min.Y },
			{ Vec3(0, 0, 1), Max.Z }, { Vec3(0, 0, -1), -Min.Z },
		};
		Brushes.push_back(B);
		return Brushes.back();
	}

	Brush& BoxWorld::AddRampX(float X0, float X1, float Y0, float Y1, float Z0, float AngleDeg)
	{
		const float A = DegToRad(AngleDeg);
		const float Top = Z0 + (X1 - X0) * std::tan(A);
		const Vec3 SlopeNormal(-std::sin(A), 0.f, std::cos(A));

		Brush B;
		B.Planes = {
			{ SlopeNormal, Dot(SlopeNormal, Vec3(X0, 0.f, Z0)) },
			{ Vec3(0, 0, -1), -Z0 },
			{ Vec3(1, 0, 0), X1 },
			{ Vec3(0, 1, 0), Y1 },
			{ Vec3(0, -1, 0), -Y0 },
			// axial bevels of the bounding box (exact box-vs-wedge sweeps)
			{ Vec3(-1, 0, 0), -X0 },
			{ Vec3(0, 0, 1), Top },
		};
		Brushes.push_back(B);
		return Brushes.back();
	}

	namespace
	{
		void ClipToBrush(TraceResult& Out, const Brush& B, const Vec3& Start, const Vec3& End, const Vec3& Mins, const Vec3& Maxs)
		{
			float Enter = -1.f;
			float Leave = 1.f;
			const Plane* HitPlane = nullptr;
			bool bStartOut = false;
			bool bEndOut = false;

			for (const Plane& P : B.Planes)
			{
				// shift the plane by the box corner that reaches furthest against its normal
				const Vec3 Corner(P.N.X < 0.f ? Maxs.X : Mins.X, P.N.Y < 0.f ? Maxs.Y : Mins.Y, P.N.Z < 0.f ? Maxs.Z : Mins.Z);
				const float Dist = P.D - Dot(P.N, Corner);
				const float D1 = Dot(Start, P.N) - Dist;
				const float D2 = Dot(End, P.N) - Dist;

				if (D1 > 0.f) { bStartOut = true; }
				if (D2 > 0.f) { bEndOut = true; }

				// the sweep stays in front of this plane (or moves away from it): this brush can't block
				if (D1 > 0.f && (D2 >= SurfaceEpsilon || D2 >= D1))
				{
					return;
				}
				// behind this plane for the whole sweep
				if (D1 <= 0.f && D2 <= 0.f)
				{
					continue;
				}
				if (D1 > D2)
				{
					const float F = std::max((D1 - SurfaceEpsilon) / (D1 - D2), 0.f);
					if (F > Enter)
					{
						Enter = F;
						HitPlane = &P;
					}
				}
				else
				{
					const float F = std::min((D1 + SurfaceEpsilon) / (D1 - D2), 1.f);
					Leave = std::min(Leave, F);
				}
			}

			if (!bStartOut)
			{
				// started inside: can move out freely; inside for the whole sweep = all solid
				Out.bStartSolid = true;
				if (!bEndOut)
				{
					Out.bAllSolid = true;
				}
				return;
			}
			if (HitPlane && Enter < Leave && Enter > -1.f && Enter < Out.Fraction)
			{
				Out.Fraction = std::max(Enter, 0.f);
				Out.Normal = HitPlane->N;
				Out.Entity = B.Entity;
				Out.SurfaceFlags = B.SurfaceFlags;
			}
		}
	}

	void BoxWorld::Trace(TraceResult& Out, const Vec3& Start, const Vec3& End, const Vec3& Mins, const Vec3& Maxs)
	{
		++TraceCount;
		Out = TraceResult();
		for (const Brush& B : Brushes)
		{
			if (!(B.ContentsFlags & (Contents::Solid | Contents::PlayerClip)))
			{
				continue;
			}
			ClipToBrush(Out, B, Start, End, Mins, Maxs);
			if (Out.bAllSolid)
			{
				break;
			}
		}
		if (Out.bAllSolid)
		{
			Out.Fraction = 0.f;
			Out.EndPos = Start;
			return;
		}
		Out.EndPos = Out.Fraction == 1.f ? End : Start + (End - Start) * Out.Fraction;
	}

	uint32_t BoxWorld::PointContents(const Vec3& Point)
	{
		uint32_t Result = 0;
		for (const Brush& B : Brushes)
		{
			bool bInside = true;
			for (const Plane& P : B.Planes)
			{
				if (Dot(P.N, Point) - P.D > 0.f)
				{
					bInside = false;
					break;
				}
			}
			if (bInside)
			{
				Result |= B.ContentsFlags;
			}
		}
		return Result;
	}
}
