#include "QMoveNet.h"

#include <cstring>

namespace QMove
{
	namespace
	{
		struct Writer
		{
			uint8_t* Data;
			size_t Capacity;
			size_t Size = 0;
			bool bOverflow = false;

			template <class T>
			void Put(const T& Value)
			{
				if (Size + sizeof(T) > Capacity)
				{
					bOverflow = true;
					return;
				}
				std::memcpy(Data + Size, &Value, sizeof(T));
				Size += sizeof(T);
			}
			void PutVec(const Vec3& V)
			{
				Put(V.X);
				Put(V.Y);
				Put(V.Z);
			}
		};

		struct Reader
		{
			const uint8_t* Data;
			size_t Size;
			size_t Pos = 0;
			bool bError = false;

			template <class T>
			void Get(T& Value)
			{
				if (Pos + sizeof(T) > Size)
				{
					bError = true;
					return;
				}
				std::memcpy(&Value, Data + Pos, sizeof(T));
				Pos += sizeof(T);
			}
			void GetVec(Vec3& V)
			{
				Get(V.X);
				Get(V.Y);
				Get(V.Z);
			}
		};

		template <class Archive, class StateT>
		void SimulationFields(Archive& Ar, StateT& S)
		{
			// order matters: identical on both sides
			Ar.Vec(S.Origin);
			Ar.Vec(S.Velocity);
			Ar.Val(S.ViewPitch);
			Ar.Val(S.ViewYaw);
			Ar.Val(S.Type);
			Ar.Val(S.Flags);
			Ar.Val(S.Powerups);
			Ar.Val(S.CommandTime);
			Ar.Val(S.PmTime);
			Ar.Val(S.LastJumpTime);
			Ar.Val(S.LastStepTime);
			Ar.Val(S.KickoffTime);
			Ar.Val(S.CrouchSlideUsed);
			Ar.Val(S.GroundEntity);
			Ar.Vec(S.GroundNormal);
			Ar.Val(S.GroundSurface);
			Ar.Val(S.bWalking);
			Ar.Val(S.bGroundPlane);
			Ar.Val(S.WaterLevel);
			Ar.Val(S.WaterType);
			Ar.Val(S.BoxMaxsZ);
			Ar.Val(S.ViewHeight);
			Ar.Val(S.Weapon);
			Ar.Val(S.WeaponStateValue);
			Ar.Val(S.WeaponTime);
			Ar.Val(S.OwnedWeapons);
			for (int I = 0; I < NumWeaponSlots; ++I)
			{
				Ar.Val(S.Ammo[I]);
			}
			Ar.Val(S.bGauntletHit);
			Ar.Val(S.BobCycle);
			Ar.Val(S.AngleResetCount);
			Ar.Val(S.ForcedPitch);
			Ar.Val(S.ForcedYaw);
		}

		template <class Archive, class StateT>
		void DiagnosticFields(Archive& Ar, StateT& S)
		{
			Ar.Val(S.LastJumpBonus);
			Ar.Val(S.LastJumpRampPart);
			Ar.Val(S.LastJumpChainPart);
			Ar.Val(S.LastJumpStepPart);
			Ar.Val(S.LastJumpVelocity);
			Ar.Val(S.LastFallDelta);
			Ar.Vec(S.LastHitNormal);
		}

		struct WriteAr
		{
			Writer W;
			template <class T> void Val(const T& V) { W.Put(V); }
			void Vec(const Vec3& V) { W.PutVec(V); }
		};

		struct ReadAr
		{
			Reader R;
			template <class T> void Val(T& V) { R.Get(V); }
			void Vec(Vec3& V) { R.GetVec(V); }
		};
	}

	size_t WriteState(const PlayerMoveState& State, uint8_t* Out, size_t Capacity, bool bWithDiagnostics)
	{
		WriteAr Ar{ Writer{ Out, Capacity } };
		const uint8_t HasDiagnostics = bWithDiagnostics ? 1 : 0;
		Ar.Val(HasDiagnostics);
		SimulationFields(Ar, State);
		if (bWithDiagnostics)
		{
			DiagnosticFields(Ar, State);
		}
		return Ar.W.bOverflow ? 0 : Ar.W.Size;
	}

	bool ReadState(PlayerMoveState& State, const uint8_t* In, size_t Size)
	{
		ReadAr Ar{ Reader{ In, Size } };
		uint8_t HasDiagnostics = 0;
		Ar.Val(HasDiagnostics);
		PlayerMoveState Result = State;
		SimulationFields(Ar, Result);
		if (HasDiagnostics)
		{
			DiagnosticFields(Ar, Result);
		}
		if (Ar.R.bError)
		{
			return false;
		}
		State = Result;
		return true;
	}

	size_t WriteCmd(const UserCmd& Cmd, uint8_t* Out, size_t Capacity)
	{
		Writer W{ Out, Capacity };
		W.Put(Cmd.Sequence);
		W.Put(Cmd.Msec16);
		W.Put(Cmd.Angles[0]);
		W.Put(Cmd.Angles[1]);
		W.Put(Cmd.ForwardMove);
		W.Put(Cmd.RightMove);
		W.Put(Cmd.UpMove);
		W.Put(Cmd.Weapon);
		W.Put(static_cast<uint8_t>(Cmd.Buttons & 0xFF));
		W.Put(Cmd.ViewTime);
		return W.bOverflow ? 0 : W.Size;
	}

	bool ReadCmd(UserCmd& Cmd, const uint8_t* In, size_t Size)
	{
		Reader R{ In, Size };
		UserCmd Result;
		uint8_t Buttons = 0;
		R.Get(Result.Sequence);
		R.Get(Result.Msec16);
		R.Get(Result.Angles[0]);
		R.Get(Result.Angles[1]);
		R.Get(Result.ForwardMove);
		R.Get(Result.RightMove);
		R.Get(Result.UpMove);
		R.Get(Result.Weapon);
		R.Get(Buttons);
		R.Get(Result.ViewTime);
		if (R.bError)
		{
			return false;
		}
		Result.Buttons = Buttons;
		Cmd = Result;
		return true;
	}

	bool SameSimulationState(const PlayerMoveState& A, const PlayerMoveState& B)
	{
		uint8_t BytesA[MaxStateBytes];
		uint8_t BytesB[MaxStateBytes];
		const size_t SizeA = WriteState(A, BytesA, sizeof(BytesA), false);
		const size_t SizeB = WriteState(B, BytesB, sizeof(BytesB), false);
		return SizeA == SizeB && std::memcmp(BytesA, BytesB, SizeA) == 0;
	}
}
