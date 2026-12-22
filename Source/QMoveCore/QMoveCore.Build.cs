using UnrealBuildTool;

// Quake movement core (section 7 of the build prompt): plain, deterministic C++ without engine types.
// The same sources also build the standalone movement test runner in Tools/MoveTests.
public class QMoveCore : ModuleRules
{
	public QMoveCore(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.NoPCHs;
		bUseUnity = false;

		// IEEE float math: server, client prediction and the test runner must produce identical results.
		FPSemantics = FPSemanticsMode.Precise;

		PublicDependencyModuleNames.Add("Core");
	}
}
