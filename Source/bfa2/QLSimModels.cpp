#include "QLSimModels.h"

#include "Materials/MaterialInstanceDynamic.h"
#include "QLMeshComponent.h"
#include "QLCore.h"
#include "QLEffects.h"

namespace
{
	const FColor Dark(20, 24, 32, 0);
	const FColor Steel(62, 72, 92, 0);
	const FColor Light(140, 152, 175, 0);
	const FColor Neon(255, 255, 255, 255);   // takes the tint
	const FColor NeonDim(255, 255, 255, 90);

	using QLSimModels::FSimBox;

	struct FAdder
	{
		TArray<FSimBox>& Out;
		void operator()(double X0, double Y0, double Z0, double X1, double Y1, double Z1, const FColor& C) const
		{
			Out.Add({ FVector(FMath::Min(X0, X1), FMath::Min(Y0, Y1), FMath::Min(Z0, Z1)), FVector(FMath::Max(X0, X1), FMath::Max(Y0, Y1), FMath::Max(Z0, Z1)), C });
		}
	};

	// The weapons after the user's own designs (2026-11-16): chunky voxel guns, a light grey body on a dark grey
	// frame, blocks in the weapon's color, a few glowing parts. Authored in voxels (1 voxel = 0.72 u), symmetric
	// left / right. Colors are sRGB.
	FColor Srgb(uint8 R, uint8 G, uint8 B, uint8 A = 0)
	{
		FColor C = FLinearColor::FromSRGBColor(FColor(R, G, B)).ToFColor(false);
		C.A = A;
		return C;
	}

	FColor WeaponAccent(uint8 W)
	{
		switch (W)
		{
		case 1: return Srgb(240, 84, 72);    // gauntlet: red (as drawn)
		case 2: return Srgb(250, 208, 50);   // machinegun: yellow
		case 3: return Srgb(124, 132, 146);  // shotgun: grey
		case 4: return Srgb(156, 100, 56);    // grenade launcher: brown
		case 5: return Srgb(240, 70, 60);    // rocket launcher: red
		case 6: return Srgb(170, 90, 240);   // lightning gun: purple
		case 7: return Srgb(70, 205, 90);    // railgun: green
		default: return Srgb(64, 128, 250);  // plasma gun: blue
		}
	}

	void BuildWeapon(uint8 W, QLSimModels::FWeaponModel& M)
	{
		const FColor L = Srgb(201, 197, 194);      // light grey
		const FColor Wt = Srgb(238, 235, 230);     // highlight
		const FColor D = Srgb(98, 94, 92);         // dark grey
		const FColor K = Srgb(44, 41, 41);         // slots, bores
		const FColor A = WeaponAccent(W);
		const FColor Cyan = Srgb(60, 240, 255, 255);
		const FColor Orange = Srgb(255, 168, 40, 255);
		const FColor Yellow = Srgb(255, 205, 60, 255);
		// a box from X0 to X1, HW wide to both sides, Z0 to Z1
		const auto B = [&M](double X0, double X1, double HW, double Z0, double Z1, const FColor& C)
		{
			M.Body.Add({ FVector(X0, -HW, Z0), FVector(X1, HW, Z1), C });
		};
		const auto S = [&M](double X0, double X1, double HW, double Z0, double Z1, const FColor& C)
		{
			M.Spinner.Add({ FVector(X0, -HW, Z0), FVector(X1, HW, Z1), C });
		};
		// the same box on the left and on the right side (Y0 to Y1 from the middle)
		const auto Q = [&M](double X0, double X1, double Y0, double Y1, double Z0, double Z1, const FColor& C)
		{
			M.Body.Add({ FVector(X0, Y0, Z0), FVector(X1, Y1, Z1), C });
			M.Body.Add({ FVector(X0, -Y1, Z0), FVector(X1, -Y0, Z1), C });
		};
		// a block with its four long edges cut one voxel deep
		const auto Ch = [&B](double X0, double X1, double HW, double Z0, double Z1, const FColor& C)
		{
			B(X0, X1, HW, Z0 + 1.0, Z1 - 1.0, C);
			B(X0, X1, HW - 1.0, Z0, Z1, C);
		};
		switch (W)
		{
		case 1: // gauntlet: a flat blade in front, a stepped red hump, a red hull, a bracket at the back
			B(8, 22, 6, -2, 1, L);
			B(8, 24, 5, -3, -2, D);
			S(22, 26, 4, -2, 1, L);            // the tip turns while it hits
			S(22, 26, 1.5, -3.2, 2.2, L);
			S(26, 28, 2, -1.5, 0.5, L);
			B(9, 12, 1.5, 1, 2.6, Yellow);
			B(12, 15, 2.5, 1, 1.5, Yellow);
			B(-6, 8, 4.5, 1, 3, A);
			B(-6, 5, 4, 3, 4.5, A);
			B(-6, 2, 3.5, 4.5, 6, A);
			B(-5, -1, 2.5, 6, 7.2, A);
			B(-12, 10, 4.5, -3, 1, D);
			Q(-10, 6, 4.5, 5.3, -0.5, 2.5, L);
			B(-10, 12, 4, -6, -3, A);
			B(-6, 8, 3, -7.5, -6, A);
			Q(-16, -12, 4, 6, -7, 8, L);
			B(-16, -12, 6, 6, 8, L);
			B(-16, -12, 6, -7, -5, L);
			B(-15, -13, 4, -5, 6, D);
			B(-12, -7, 3, 3, 5.5, L);
			B(-19, -16, 2, -3, 3, D);
			M.SpinPivot = FVector(0, 0, -0.5);
			M.Muzzle = FVector(28, 0, -0.5);
			break;
		case 2: // machinegun: a thick barrel block, a yellow collar, a carrying handle, a hooked yellow stock
			Ch(11, 23, 4.5, -4, 4, L);
			B(12, 22, 3.5, -5, -4, D);
			S(23, 26.5, 2.5, -1, 1, L);        // the muzzle turns while firing
			S(23, 26.5, 1, -2.5, 2.5, L);
			S(26.5, 27, 1.2, -1.2, 1.2, K);
			B(5, 8, 5.5, 2, 5.5, A);
			B(8, 11, 5.5, -6, 5.5, A);
			Ch(-8, 8, 4, -3, 4, L);
			B(-6, 8, 3.5, -5, -3, D);
			B(-5, -3, 1.5, 4, 7, L);
			B(2, 4, 1.5, 4, 7, L);
			B(-6, 5, 1.5, 7, 8.5, L);
			B(0, 6, 3, -12, -5, D);
			B(-6, -3, 2, -11, -5, D);
			B(-3, 0, 1, -8, -7, D);
			B(-12, -8, 2.5, -2, 2.5, D);
			B(-19, -11, 3, 0, 4.5, A);
			B(-19, -16, 3, -7, 0, A);
			B(-16, -13, 3, -7, -5, A);
			M.Muzzle = FVector(27, 0, 0);
			break;
		case 3: // shotgun: slim and long, a stepped pump under the barrel, a stepped stock
			B(2, 24, 2, 0, 3, L);
			B(6, 22, 1, 3, 3.6, Wt);
			B(2, 22, 1.5, -2, 0, D);
			B(22, 26, 2.5, -2.5, 3.5, L);
			B(26, 26.4, 1.3, 0.3, 2.7, K);
			B(6, 18, 2.8, -3.5, -0.5, A);
			B(8, 16, 2.8, -5, -3.5, A);
			B(10, 14, 2.8, -6, -5, A);
			B(-8, 4, 2.5, -3, 3.5, D);
			B(-2, 2, 1.5, 3.5, 5, L);
			B(-6, -4, 1, 3.5, 5.5, A);
			B(-7, -4, 1.8, -9, -3, D);
			B(-4, -1, 0.8, -6, -5, D);
			B(-12, -8, 1.8, -1, 2.5, D);
			B(-20, -12, 2.2, 0, 4, A);
			B(-20, -15, 2.2, -3, 0, A);
			B(-20, -17.5, 2.2, -6, -3, A);
			M.Muzzle = FVector(26.4, 0, 1.5);
			break;
		case 4: // grenade launcher: a long shroud with a slot, a big magazine, a glowing strip, brown blocks
			Ch(4, 24, 4, -2, 4, L);
			B(24, 27, 3, -1.5, 3, L);
			B(27, 27.4, 2, -0.8, 2.3, K);
			Q(9, 19, 4, 4.3, 0.5, 2.5, K);
			B(10, 22, 3.5, -5, -2, A);
			B(12, 20, 3.5, -6.5, -5, A);
			B(4, 10, 3.6, -3.6, -2, Orange);
			B(0, 9, 4.5, -12, -3.6, D);
			B(-7, -3, 2.2, -11, -3, D);
			B(-10, 4, 3.5, -3, 3, D);
			B(0, 10, 2.5, 4, 5.5, L);
			B(2, 7, 1.5, 5.5, 6.5, L);
			B(-9, 0, 3.8, 3, 6, A);
			B(-7, -2, 3, 6, 7, A);
			B(-14, -10, 2.5, -2, 2.5, D);
			B(-21, -12, 2.8, 0, 4, A);
			B(-21, -18, 2.8, -7, 0, A);
			B(-18, -14, 2.8, -7, -5, A);
			M.Muzzle = FVector(27.4, 0, 0.8);
			break;
		case 5: // rocket launcher: a big tube with a red band, a red panel, a sight loop, a heavy rear
			Ch(8, 24, 5, -4.5, 4.5, L);
			B(24, 24.4, 3.5, -3, 3, K);
			B(11, 14, 5.4, -5, 4.9, A);
			B(-6, 8, 4, -3.5, 3.5, D);
			Q(-4, 6, 4, 4.6, -2, 1.5, L);
			B(-2, 8, 3.5, 3.5, 5, A);
			B(-10, -8.5, 1.5, 4, 7, L);
			B(-4, -2.5, 1.5, 3.5, 7, L);
			B(-10, -2.5, 1.5, 7, 8.2, L);
			Ch(-20, -6, 4.8, -4, 4, L);
			B(-15, -10.5, 3.5, 4, 5.5, A);
			Q(-12, -9.5, 4.8, 5.3, -3.5, 4, A);
			B(-16, 6, 2.5, -5.5, -3.5, D);
			B(-4, 2, 2.5, -7.5, -5.5, D);
			B(-9, -6, 2, -11, -5.5, D);
			M.Muzzle = FVector(24.4, 0, 0);
			break;
		case 6: // lightning gun: an open jaw with the arc inside, a purple collar, glowing strips
			B(8, 24, 6, 1.5, 4.5, L);
			B(24, 25.5, 5, 2, 4, L);
			B(8, 23, 5, -1, 1.5, K);
			B(21, 23.4, 3.5, -0.6, 1.1, Cyan);
			B(8, 22, 6, -3, -1, L);
			B(10, 20, 5, -4, -3, L);
			B(3, 8, 6.5, -5, 5.5, A);
			Ch(-10, 3, 4, -3, 3, L);
			B(-6, 3, 3, 3, 5, L);
			B(-5, 2, 1.5, 5, 5.6, Cyan);
			Q(-3, 1, 4, 4.5, -1.5, 1, Cyan);
			B(-10, 2, 3, -5, -3, D);
			B(-9, -6, 2, -11, -5, D);
			B(-6, -1, 1, -9, -8, D);
			B(-2, -1, 1, -8, -5, D);
			B(-18, -10, 3, -2, 2.5, D);
			B(-19, -9, 3.5, 2.5, 6, A);
			B(-19, -15, 3.5, -1, 2.5, A);
			M.Muzzle = FVector(25.5, 0, 0.2);
			break;
		case 7: // railgun: two long rails with the charge between them, a green collar and fairing, a scope
			B(6, 28, 5, 1.5, 4.5, L);
			B(6, 26, 3.5, -0.5, 1.5, D);
			B(22, 27, 4.4, -0.4, 1.4, Cyan);
			B(8, 26, 5, -2.5, -0.5, L);
			B(10, 24, 4, -3.5, -2.5, L);
			B(1, 6, 5.5, -3, 5, A);
			B(1, 4.5, 5.5, -5, -3, A);
			B(1, 3, 5.5, -6.5, -5, A);
			Ch(-12, 1, 3.5, -3, 3, L);
			B(-6, 3, 2.5, 3, 7, L);
			B(-4, 2, 1.5, 7, 7.6, Cyan);
			B(-20, -6, 4, 3, 5.5, A);
			B(-20, -12, 4, 0.5, 3, A);
			B(-14, 2, 2.8, -5, -3, D);
			B(-11, -8, 2, -10, -5, A);
			B(-8, -5.5, 2, -10, -8.5, A);
			B(-20, -12, 3, -3, 0.5, L);
			M.Muzzle = FVector(28, 0, 0.5);
			break;
		default: // plasma gun: bulky layered plates, blue panels, glowing windows, a grip ring
			Ch(6, 22, 5, -4, 4, L);
			B(8, 24, 6, 4, 5.5, L);
			B(11, 19, 3.5, 5.5, 6.8, A);
			B(7, 23, 6, -5.5, -4, L);
			B(22, 22.6, 3.5, -2.5, 2.5, K);
			B(22.6, 23.4, 2, -1.2, 1.2, Cyan);
			Q(17, 20, 5, 5.5, -2.5, 2, Cyan);
			Q(8, 16, 5, 5.6, -3.5, -1, A);
			Q(10, 14, 5, 5.6, -1, 0.5, A);
			B(-4, 6, 4.2, -4.5, 4.5, D);
			Q(0, 1, 4.2, 4.6, -2, 2.5, L);
			Q(3, 4, 4.2, 4.6, -2, 2.5, L);
			B(-5, 4, 3.8, -7.5, -4.5, L);
			Q(-2, 1, 3.8, 4.4, -6.5, -5, Cyan);
			Ch(-14, -2, 5, 1, 6, L);
			B(-8, -3, 5.4, 3, 6.4, A);
			B(-6, -2, 3, 6.4, 7.4, A);
			B(-16, -8, 3.5, 6, 7, D);
			B(-18, -4, 4, -4, 1, D);
			B(-22, -16, 3, -1, 4, L);
			B(-12, -9.5, 2, -11, -4, A);
			B(-9.5, -6, 2, -11, -9.5, A);
			B(-6.5, -5, 2, -9.5, -7.5, A);
			M.Muzzle = FVector(23.4, 0, 0);
			break;
		}
		// voxels -> Quake units
		constexpr double VoxelSize = 0.72;
		FBox3d Bounds(ForceInit);
		for (TArray<FSimBox>* List : { &M.Body, &M.Spinner })
		{
			for (FSimBox& Box : *List)
			{
				Box.Min *= VoxelSize;
				Box.Max *= VoxelSize;
				Bounds += Box.Min;
				Bounds += Box.Max;
			}
		}
		M.Muzzle *= VoxelSize;
		M.SpinPivot *= VoxelSize;
		M.Center = Bounds.GetCenter();
	}
}

namespace QLSimModels
{
	const FWeaponModel& Weapon(uint8 W)
	{
		static FWeaponModel Models[9];
		static bool bMade = false;
		if (!bMade)
		{
			bMade = true;
			for (uint8 I = 1; I < 9; ++I)
			{
				BuildWeapon(I, Models[I]);
			}
		}
		return Models[FMath::Clamp<int32>(W, 1, 8)];
	}

	FLinearColor WeaponNeon(uint8 W)
	{
		FColor C = WeaponAccent(FMath::Clamp<uint8>(W, 1, 8));
		return FLinearColor(C.R / 255.f, C.G / 255.f, C.B / 255.f);
	}

	void Item(QMove::ItemId Id, TArray<FSimBox>& Out, TArray<FSimBox>& OutRing)
	{
		using QMove::ItemId;
		const FAdder B{ Out };
		const FAdder R{ OutRing };
		const QMove::ItemDef& Def = QMove::GetItemDef(Id);
		switch (Def.Category)
		{
		case QMove::ItemCategory::Weapon:
		{
			const FWeaponModel& M = Weapon(static_cast<uint8>(Def.Param));
			for (const TArray<FSimBox>* List : { &M.Body, &M.Spinner })
			{
				for (const FSimBox& Box : *List)
				{
					Out.Add({ (Box.Min - M.Center) * 1.5, (Box.Max - M.Center) * 1.5, Box.Color });
				}
			}
			break;
		}
		case QMove::ItemCategory::Ammo: // a data crate with glowing bands
			B(-5, -5, -5, 5, 5, 5, Dark);
			B(-5.4, -5.4, -1, 5.4, 5.4, 1, Neon);
			B(-1, -5.4, -5.4, 1, 5.4, 5.4, NeonDim);
			B(-3, -3, 5, 3, 3, 6, Steel);
			break;
		case QMove::ItemCategory::Health:
		{
			// a cross of three bars; the mega health in a cage
			const double S = Id == ItemId::HealthSmall ? 5.0 : (Id == ItemId::HealthMedium ? 8.0 : (Id == ItemId::HealthLarge ? 10.0 : 12.0));
			const double T = S / 3.0;
			B(-S, -T, -T, S, T, T, Neon);
			B(-T, -S, -T, T, S, T, Neon);
			B(-T, -T, -S, T, T, S, Neon);
			if (Id == ItemId::HealthMega)
			{
				for (int32 Corner = 0; Corner < 8; ++Corner)
				{
					const double X = (Corner & 1) ? 13.0 : -15.0, Y = (Corner & 2) ? 13.0 : -15.0, Z = (Corner & 4) ? 13.0 : -15.0;
					R(X, Y, Z, X + 2.0, Y + 2.0, Z + 2.0, Light);
				}
			}
			break;
		}
		case QMove::ItemCategory::Armor:
			if (Id == ItemId::ArmorShard)
			{
				B(-3.5, -1.2, -3.5, 3.5, 1.2, 3.5, Steel);
				B(-2, -1.6, -2, 2, 1.6, 2, Neon);
			}
			else
			{
				// a chest plate
				B(-7, -3, -7, 7, 3, 6, Dark);
				B(-10, -3, 3, -7, 3, 8, Steel);
				B(7, -3, 3, 10, 3, 8, Steel);
				B(-5, 3, -1, 5, 3.7, 1, Neon);
				B(-1, 3, -5, 1, 3.7, 4, Neon);
				B(-5, -3.7, -1, 5, -3, 1, Neon);
				B(-1, -3.7, -5, 1, -3, 4, Neon);
				B(-3, -2, 6, 3, 2, 8, Steel);
			}
			break;
		case QMove::ItemCategory::Powerup:
			// a diamond of stacked plates, four satellites around it
			B(-3, -3, -11, 3, 3, -7, Neon);
			B(-6, -6, -7, 6, 6, -3, Neon);
			B(-9, -9, -3, 9, 9, 3, Neon);
			B(-6, -6, 3, 6, 6, 7, Neon);
			B(-3, -3, 7, 3, 3, 11, Neon);
			R(14, -2, -2, 18, 2, 2, Light);
			R(-18, -2, -2, -14, 2, 2, Light);
			R(-2, 14, -2, 2, 18, 2, Light);
			R(-2, -18, -2, 2, -14, 2, Light);
			break;
		default: // holdables: a case with a mark
			B(-6, -4, -5, 6, 4, 5, Steel);
			B(-4, 4, -1, 4, 4.6, 1, Neon);
			B(-1, 4, -4, 1, 4.6, 4, Neon);
			B(-4, -4.6, -1, 4, -4, 1, Neon);
			B(-1, -4.6, -4, 1, -4, 4, Neon);
			B(-2, -1, 5, 2, 1, 7, Dark);
			break;
		}
	}

	void AddBoxes(UQLMeshComponent* Mesh, int32 Section, const TArray<FSimBox>& Boxes, const FTransform& Place, UMaterialInterface* Material)
	{
		if (!Mesh)
		{
			return;
		}
		TArray<FVector> Positions;
		TArray<int32> Indices;
		TArray<FVector> Normals;
		TArray<FColor> Colors;
		Positions.Reserve(Boxes.Num() * 24);
		static const FVector FaceNormals[6] = { FVector(1, 0, 0), FVector(-1, 0, 0), FVector(0, 1, 0), FVector(0, -1, 0), FVector(0, 0, 1), FVector(0, 0, -1) };
		for (const FSimBox& Box : Boxes)
		{
			const FVector C = (Box.Min + Box.Max) * 0.5;
			const FVector E = (Box.Max - Box.Min) * 0.5;
			for (const FVector& N : FaceNormals)
			{
				// two axes spanning the face
				const FVector U = FMath::Abs(N.X) > 0.5 ? FVector(0, 1, 0) : FVector(1, 0, 0);
				const FVector V = FVector::CrossProduct(N, U);
				const FVector Corner[4] = { C + (N - U - V) * E, C + (N + U - V) * E, C + (N + U + V) * E, C + (N - U + V) * E };
				const int32 First = Positions.Num();
				const FVector WorldNormal = Place.TransformVectorNoScale(N);
				for (const FVector& P : Corner)
				{
					Positions.Add(Place.TransformPosition(P) * QL::UnitScale);
					Normals.Add(WorldNormal);
					Colors.Add(Box.Color);
				}
				// the engine's front faces have their cross product pointing away from the viewer
				const bool bFlip = FVector::DotProduct(FVector::CrossProduct(Corner[1] - Corner[0], Corner[2] - Corner[0]), N) > 0.0;
				static const int32 Tri[6] = { 0, 1, 2, 0, 2, 3 };
				static const int32 Flipped[6] = { 0, 2, 1, 0, 3, 2 };
				for (int32 K = 0; K < 6; ++K)
				{
					Indices.Add(First + (bFlip ? Flipped[K] : Tri[K]));
				}
			}
		}
		Mesh->CreateMeshSection(Section, Positions, Indices, Normals, TArray<FVector2D>(), Colors, TArray<FProcMeshTangent>(), false);
		if (Material)
		{
			Mesh->SetMaterial(Section, Material);
		}
	}

	UMaterialInstanceDynamic* BodyMaterial(UObject* Outer, const FLinearColor& Tint, float Glow)
	{
		UMaterialInterface* Base = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/Sim/M_SimBody.M_SimBody"));
		if (!Base)
		{
			return Cast<UMaterialInstanceDynamic>(QLFx::ColorMaterial(Outer, Tint));
		}
		UMaterialInstanceDynamic* Instance = UMaterialInstanceDynamic::Create(Base, Outer);
		Instance->SetVectorParameterValue(TEXT("Tint"), Tint);
		Instance->SetScalarParameterValue(TEXT("Glow"), Glow);
		return Instance;
	}

	UMaterialInstanceDynamic* WeaponMaterial(UObject* Outer)
	{
		// matte, in its own colors (no tint), lit a little by itself so the shadow side stays readable
		UMaterialInstanceDynamic* Instance = BodyMaterial(Outer, FLinearColor::White, 3.f);
		if (Instance)
		{
			Instance->SetScalarParameterValue(TEXT("Ambient"), 1.5f);
			Instance->SetScalarParameterValue(TEXT("Metallic"), 0.f);
			Instance->SetScalarParameterValue(TEXT("Roughness"), 0.9f);
		}
		return Instance;
	}

	UMaterialInstanceDynamic* GlowMaterial(UObject* Outer, const FLinearColor& Tint, float Brightness)
	{
		UMaterialInterface* Base = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/Sim/M_SimGlow.M_SimGlow"));
		if (!Base)
		{
			return Cast<UMaterialInstanceDynamic>(QLFx::ColorMaterial(Outer, Tint));
		}
		UMaterialInstanceDynamic* Instance = UMaterialInstanceDynamic::Create(Base, Outer);
		Instance->SetVectorParameterValue(TEXT("Tint"), Tint);
		Instance->SetScalarParameterValue(TEXT("Brightness"), Brightness);
		return Instance;
	}

	UQLMeshComponent* NewMesh(AActor* Owner, USceneComponent* Parent, bool bCastShadow)
	{
		UQLMeshComponent* Mesh = NewObject<UQLMeshComponent>(Owner, NAME_None, RF_Transient);
		Mesh->SetupAttachment(Parent);
		Mesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		Mesh->SetCastShadow(bCastShadow);
		Mesh->SetCanEverAffectNavigation(false);
		Mesh->RegisterComponent();
		return Mesh;
	}
}

// ---------------------------------------------------------------------------------------------------------------
// player models

void UQLSimPlayerModel::Setup(bool bEnemy, const FLinearColor& Tint)
{
	AActor* Owner = GetOwner();
	if (!Owner)
	{
		return;
	}
	if (!Torso)
	{
		Torso = QLSimModels::NewMesh(Owner, this, true);
		Head = QLSimModels::NewMesh(Owner, Torso, true);
		for (int32 I = 0; I < 2; ++I)
		{
			Legs[I] = QLSimModels::NewMesh(Owner, this, true);
			Arms[I] = QLSimModels::NewMesh(Owner, Torso, true);
		}
		Gun = QLSimModels::NewMesh(Owner, Arms[0], true);
	}
	Material = QLSimModels::BodyMaterial(this, Tint, 3.f);
	bBuilt = true;
	bEnemyBuilt = bEnemy;
	BuiltTint = Tint;
	ShownWeapon = 255;

	// bright bodies that take the tint (like bright skins): the suit a little, the plates more, the neon fully
	const FColor Suit(96, 100, 110, 110);
	const FColor Plate(170, 176, 190, 160);
	TArray<FSimBox> TorsoBoxes, HeadBoxes, LegBoxes, ArmBoxes;
	const FAdder T{ TorsoBoxes };
	const FAdder H{ HeadBoxes };
	const FAdder L{ LegBoxes };
	const FAdder A{ ArmBoxes };
	if (!bEnemy)
	{
		// the Runner: slim, a visor, a core in the chest
		T(-3, -5, 0, 3, 5, 6, Suit);
		T(-4, -7, 6, 4, 7, 18, Plate);
		T(4, -2, 9, 4.7, 2, 13, Neon);
		T(-6, -4, 8, -4, 4, 16, Suit);
		T(-6.6, -1, 9, -6, 1, 15, NeonDim);
		T(-3, -10, 14, 3, -7, 18, Plate);
		T(-3, 7, 14, 3, 10, 18, Plate);
		H(-3.5, -3.5, 0, 3.5, 3.5, 8, Plate);
		H(3.5, -3, 3, 4.3, 3, 5.5, Neon);
		H(-1, -1, 8, 1, 1, 9, Plate);
		L(-2.5, -2.5, -11, 2.5, 2.5, 0, Suit);
		L(-2, -2, -20, 2, 2, -11, Plate);
		L(-2, -2.5, -22, 5, 2.5, -20, Plate);
		L(2.5, -1.5, -12, 3.1, 1.5, -10, Neon);
		A(-2, -2, -9, 2, 2, 0, Suit);
		A(0, -1.5, -9, 9, 1.5, -6, Plate);
		A(3, -1.8, -9.4, 5, 1.8, -5.6, NeonDim);
	}
	else
	{
		// the Daemon: heavy, horned, one eye, a crossed chest
		T(-4, -6, 0, 4, 6, 5, Suit);
		T(-5, -8, 5, 5, 8, 18, Suit);
		T(5, -5, 7, 5.7, -3.5, 16, Neon);
		T(5, 3.5, 7, 5.7, 5, 16, Neon);
		T(5, -5, 11, 5.7, 5, 12.5, Neon);
		T(-7, -5, 7, -5, 5, 17, Plate);
		T(-2, -13, 15, 2, -8, 21, Plate);
		T(-2, 8, 15, 2, 13, 21, Plate);
		T(-1, -13.6, 21, 1, -11.5, 24, Neon);
		T(-1, 11.5, 21, 1, 13.6, 24, Neon);
		H(-4, -4, 0, 4, 4, 7, Suit);
		H(4, -1.5, 2.5, 4.8, 1.5, 5, Neon);
		H(-1, -5, 6, 1, -3, 11, Plate);
		H(-1, 3, 6, 1, 5, 11, Plate);
		L(-3, -3, -11, 3, 3, 0, Suit);
		L(-2.5, -2.5, -20, 2.5, 2.5, -11, Suit);
		L(2.5, -1.5, -19, 3.1, 1.5, -12, Neon);
		L(-3, -3, -22, 6, 3, -20, Plate);
		A(-2.5, -2.5, -9, 2.5, 2.5, 0, Suit);
		A(0, -2, -9.5, 9, 2, -5.5, Suit);
		A(3, -2.3, -9.8, 4.5, 2.3, -5.2, Neon);
	}
	Torso->ClearAllMeshSections();
	Head->ClearAllMeshSections();
	QLSimModels::AddBoxes(Torso, 0, TorsoBoxes, FTransform::Identity, Material);
	QLSimModels::AddBoxes(Head, 0, HeadBoxes, FTransform::Identity, Material);
	for (int32 I = 0; I < 2; ++I)
	{
		Legs[I]->ClearAllMeshSections();
		Arms[I]->ClearAllMeshSections();
		QLSimModels::AddBoxes(Legs[I], 0, LegBoxes, FTransform::Identity, Material);
		QLSimModels::AddBoxes(Arms[I], 0, ArmBoxes, FTransform::Identity, Material);
		Legs[I]->SetRelativeLocation(FVector(0.0, I == 0 ? 3.5 : -3.5, -2.0) * QL::UnitScale);
		Arms[I]->SetRelativeLocation(FVector(0.0, I == 0 ? 9.5 : -9.5, 16.0) * QL::UnitScale);
	}
	Torso->SetRelativeLocation(FVector(0.0, 0.0, -2.0) * QL::UnitScale);
	Head->SetRelativeLocation(FVector(0.0, 0.0, 18.5) * QL::UnitScale);
	Gun->SetRelativeLocation(FVector(10.0, 0.0, -7.5) * QL::UnitScale);
	SetModelVisible(bShown);
	SetOwnerHidden(bOwnerHidden);
}

void UQLSimPlayerModel::SetModelVisible(bool bInVisible)
{
	bShown = bInVisible;
	for (UQLMeshComponent* Part : { Torso.Get(), Head.Get(), Legs[0].Get(), Legs[1].Get(), Arms[0].Get(), Arms[1].Get(), Gun.Get() })
	{
		if (Part && Part->IsVisible() != bInVisible)
		{
			Part->SetVisibility(bInVisible);
		}
	}
}

void UQLSimPlayerModel::SetOwnerHidden(bool bHidden)
{
	bOwnerHidden = bHidden;
	for (UQLMeshComponent* Part : { Torso.Get(), Head.Get(), Legs[0].Get(), Legs[1].Get(), Arms[0].Get(), Arms[1].Get(), Gun.Get() })
	{
		if (Part)
		{
			Part->SetOwnerNoSee(bHidden);
		}
	}
}

void UQLSimPlayerModel::Animate(const FInput& In, const FVector& Origin)
{
	if (!bBuilt)
	{
		return;
	}
	const double Now = FPlatformTime::Seconds();
	const float Dt = static_cast<float>(FMath::Clamp(Now - LastSeconds, 0.0, 0.1));
	LastSeconds = Now;

	if (ShownWeapon != In.Weapon)
	{
		ShownWeapon = In.Weapon;
		Gun->ClearAllMeshSections();
		if (In.Weapon >= 1 && In.Weapon <= 8)
		{
			const QLSimModels::FWeaponModel& M = QLSimModels::Weapon(In.Weapon);
			UMaterialInstanceDynamic* GunMaterial = QLSimModels::WeaponMaterial(this);
			QLSimModels::AddBoxes(Gun, 0, M.Body, FTransform::Identity, GunMaterial);
			QLSimModels::AddBoxes(Gun, 1, M.Spinner, FTransform::Identity, GunMaterial);
			MuzzleLocal = M.Muzzle;
		}
	}

	const float Speed = static_cast<float>(FVector(In.Velocity.X, In.Velocity.Y, 0.0).Size());
	const float WantedStride = In.bOnGround ? FMath::Clamp(Speed / 320.f, 0.f, 1.f) : 0.f;
	Stride = FMath::FInterpTo(Stride, WantedStride, Dt, 12.f);
	if (In.bOnGround)
	{
		Phase = FMath::Fmod(Phase + Dt * FMath::Clamp(Speed, 0.f, 700.f) / 26.0, 2.0 * UE_DOUBLE_PI);
	}
	float LegA = static_cast<float>(FMath::Sin(Phase)) * Stride * 40.f;
	float LegB = -LegA;
	float Lower = 0.f;
	if (!In.bOnGround)
	{
		LegA = 30.f;
		LegB = -34.f;
	}
	else if (In.bDucked)
	{
		LegA += 48.f;
		LegB += 48.f;
		Lower = 8.f;
	}
	SetWorldLocationAndRotation(Origin - FVector(0.0, 0.0, Lower * QL::UnitScale), FRotator(0.f, In.ViewYaw, 0.f));
	Legs[0]->SetRelativeRotation(FRotator(LegA, 0.f, 0.f));
	Legs[1]->SetRelativeRotation(FRotator(LegB, 0.f, 0.f));
	const float Pitch = FMath::Clamp(In.ViewPitch, -80.f, 80.f);
	Torso->SetRelativeRotation(FRotator(Pitch * 0.3f, 0.f, 0.f));
	Head->SetRelativeRotation(FRotator(Pitch * 0.5f, 0.f, 0.f));
	// the gun arm aims, and kicks for a moment after a shot
	const float Kick = static_cast<float>(FMath::Clamp(1.0 - (Now - FireSeconds) / 0.15, 0.0, 1.0)) * 10.f;
	Arms[0]->SetRelativeRotation(FRotator(Pitch * 0.7f + Kick, 0.f, 0.f));
	Arms[1]->SetRelativeRotation(FRotator(Pitch * 0.7f - static_cast<float>(FMath::Sin(Phase)) * Stride * 12.f, 0.f, 0.f));
}

bool UQLSimPlayerModel::GetMuzzle(FVector& Location, FVector& Forward) const
{
	if (!bBuilt || !bShown || !Gun || ShownWeapon == 255 || ShownWeapon == 0)
	{
		return false;
	}
	const FTransform& T = Gun->GetComponentTransform();
	Location = T.TransformPosition(MuzzleLocal * QL::UnitScale);
	Forward = T.GetUnitAxis(EAxis::X);
	return true;
}
