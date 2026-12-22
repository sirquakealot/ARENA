// Copyright Epic Games, Inc. All Rights Reserved.

#include "bfa2.h"
#include "Modules/ModuleManager.h"
#include "QLCore.h"
#include "QLCvars.h"

DEFINE_LOG_CATEGORY(LogQL);

class FQLGameModule : public FDefaultGameModuleImpl
{
public:
	virtual void StartupModule() override
	{
		QLCvars::Register();
	}
};

IMPLEMENT_PRIMARY_GAME_MODULE( FQLGameModule, bfa2, "bfa2" );
