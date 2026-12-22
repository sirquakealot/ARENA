#include "QLPlayerState.h"

#include "Net/UnrealNetwork.h"

AQLPlayerState::AQLPlayerState()
{
	Medals.Init(0, static_cast<int32>(EQLMedal::Count));
}

void AQLPlayerState::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);
	DOREPLIFETIME(AQLPlayerState, Frags);
	DOREPLIFETIME(AQLPlayerState, Kills);
	DOREPLIFETIME(AQLPlayerState, Deaths);
	DOREPLIFETIME(AQLPlayerState, DamageGiven);
	DOREPLIFETIME(AQLPlayerState, DamageTaken);
	DOREPLIFETIME(AQLPlayerState, Shots);
	DOREPLIFETIME(AQLPlayerState, Hits);
	DOREPLIFETIME(AQLPlayerState, Leeched);
	DOREPLIFETIME(AQLPlayerState, Medals);
	DOREPLIFETIME(AQLPlayerState, bReady);
	DOREPLIFETIME(AQLPlayerState, JoinTime);
	DOREPLIFETIME(AQLPlayerState, bQueued);
	DOREPLIFETIME(AQLPlayerState, Team);
	DOREPLIFETIME(AQLPlayerState, RailColor1);
	DOREPLIFETIME(AQLPlayerState, RailColor2);
	DOREPLIFETIME(AQLPlayerState, Model);
	DOREPLIFETIME(AQLPlayerState, bPortalGun);
	DOREPLIFETIME(AQLPlayerState, RaceBest);
	DOREPLIFETIME(AQLPlayerState, RaceLast);
	DOREPLIFETIME(AQLPlayerState, RaceStart);
	DOREPLIFETIME(AQLPlayerState, RaceNext);
	DOREPLIFETIME(AQLPlayerState, QueuePosition);
}

void AQLPlayerState::ResetStats()
{
	SetScore(0.f);
	Frags = 0;
	DamagePointRest = 0;
	Kills = 0;
	Deaths = 0;
	DamageGiven = 0;
	DamageTaken = 0;
	Shots = 0;
	Hits = 0;
	Leeched = 0;
	Medals.Init(0, static_cast<int32>(EQLMedal::Count));
	LastKillTime = -100.0;
	RailStreak = 0;
	ForceNetUpdate();
}

void AQLPlayerState::AddMedal(EQLMedal Medal)
{
	const int32 Index = static_cast<int32>(Medal);
	if (Medals.IsValidIndex(Index))
	{
		++Medals[Index];
	}
}
