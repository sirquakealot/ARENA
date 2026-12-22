#include "QLLocalPlayer.h"

#include "GameFramework/PlayerController.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "HAL/IConsoleManager.h"
#include "QLDiag.h"

bool UQLLocalPlayer::Exec(UWorld* InWorld, const TCHAR* Cmd, FOutputDevice& Ar)
{
	// "exec" is Quake's here: the player controller hands it to QLConfig
	const TCHAR* Rest = Cmd;
	if (FParse::Command(&Rest, TEXT("EXEC")) && PlayerController && PlayerController->ProcessConsoleExec(Cmd, Ar, PlayerController->GetPawn()))
	{
		return true;
	}
	return Super::Exec(InWorld, Cmd, Ar);
}

FString UQLLocalPlayer::GetGameLoginOptions() const
{
	// -qlnetver=<n>: test of the version check (pretends to be another release)
	int32 Version = QLDiag::NetVersion;
	FParse::Value(FCommandLine::Get(), TEXT("qlnetver="), Version);
	// the own name (cvar "name") goes along with the login: the server knows it from the start (no "renamed")
	FString Options = Super::GetGameLoginOptions() + FString::Printf(TEXT("?ver=%d"), Version);
	if (const IConsoleVariable* NameVar = IConsoleManager::Get().FindConsoleVariable(TEXT("name")))
	{
		const FString Name = NameVar->GetString().TrimStartAndEnd().Left(36);
		if (!Name.IsEmpty())
		{
			// URL options: ? = # % and blanks escaped (AQLGameMode::InitNewPlayer reads them back)
			FString Escaped;
			for (const TCHAR C : Name)
			{
				Escaped += (C == TEXT('?') || C == TEXT('=') || C == TEXT('#') || C == TEXT('%') || C == TEXT(' ') || C == TEXT('"'))
					? FString::Printf(TEXT("%%%02X"), static_cast<uint32>(C)) : FString::Chr(C);
			}
			Options += TEXT("?QLName=") + Escaped;
		}
	}
	return Options;
}
