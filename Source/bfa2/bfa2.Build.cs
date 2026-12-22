// Copyright Epic Games, Inc. All Rights Reserved.

using UnrealBuildTool;

public class bfa2 : ModuleRules
{
	public bfa2(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
		// files share helper names in anonymous namespaces: each file on its own
		bUseUnity = false;

		PublicDependencyModuleNames.AddRange(new string[] { "Core", "CoreUObject", "Engine", "InputCore", "EnhancedInput", "QMoveCore" });

		PrivateDependencyModuleNames.AddRange(new string[] { "PhysicsCore", "RenderCore", "RHI", "ProceduralMeshComponent", "ImageWrapper", "AudioMixer", "AudioExtensions", "VorbisAudioDecoder", "Json", "SlateCore", "Slate", "MeshDescription", "StaticMeshDescription", "Sockets", "Networking", "Voice", "dr_libs", "MoviePlayer" });

		// FSoundQualityInfo (Ogg Vorbis decoding of Quake Live sounds) lives in a header of the TargetPlatform module
		PrivateIncludePathModuleNames.Add("TargetPlatform");
	}
}
