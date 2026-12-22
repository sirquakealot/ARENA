// The game's own mesh component in place of UE's ProceduralMeshComponent (performance, user 23.11.: "more fps").
// The same sections and calls (CreateMeshSection, UpdateMeshSection, ...), made from Epic's ProceduralMeshComponent with
// three differences that cost the procedural mesh a lot every frame:
//  - a moved part is not entered into the renderer's scene anew with all its draw commands (the procedural mesh's
//    proxy lacks bStaticElementsAlwaysUseProxyPrimitiveUniformBuffer, so every player part, item and sprite that moved
//    was re-cached every frame);
//  - an update sends only what changed (an animated model: positions and normals; light: only the colors) and new bounds
//    only when the model grows out of the bounds the renderer has (grown by a quarter, so it settles);
//  - static draw (SetStaticDraw, the map's pieces): drawn through the renderer's cached draw commands like a static mesh
//    instead of building every section's draw anew each frame.
// No collision (the map's physics parts and the island keep the procedural mesh).

#pragma once

#include "CoreMinimal.h"
#include "Components/MeshComponent.h"
#include "ProceduralMeshComponent.h"
#include "QLMeshComponent.generated.h"

UCLASS(ClassGroup = (QL))
class BFA2_API UQLMeshComponent : public UMeshComponent
{
	GENERATED_BODY()

public:
	UQLMeshComponent(const FObjectInitializer& ObjectInitializer);

	// Create or replace a section (arrays other than Vertices / Triangles may be empty).
	void CreateMeshSection(int32 SectionIndex, const TArray<FVector>& Vertices, const TArray<int32>& Triangles, const TArray<FVector>& Normals,
		const TArray<FVector2D>& UV0, const TArray<FColor>& VertexColors, const TArray<FProcMeshTangent>& Tangents, bool bCreateCollision = false)
	{
		const TArray<FVector2D> Empty;
		CreateMeshSection(SectionIndex, Vertices, Triangles, Normals, UV0, Empty, Empty, Empty, VertexColors, Tangents, bCreateCollision);
	}
	void CreateMeshSection(int32 SectionIndex, const TArray<FVector>& Vertices, const TArray<int32>& Triangles, const TArray<FVector>& Normals,
		const TArray<FVector2D>& UV0, const TArray<FVector2D>& UV1, const TArray<FVector2D>& UV2, const TArray<FVector2D>& UV3,
		const TArray<FColor>& VertexColors, const TArray<FProcMeshTangent>& Tangents, bool bCreateCollision = false);
	// New positions (required, same count) and optionally normals, UV0, colors, tangents (empty = unchanged).
	void UpdateMeshSection(int32 SectionIndex, const TArray<FVector>& Vertices, const TArray<FVector>& Normals, const TArray<FVector2D>& UV0,
		const TArray<FColor>& VertexColors, const TArray<FProcMeshTangent>& Tangents);
	// Only new vertex colors (the light on a model): nothing else is sent.
	void UpdateMeshSectionColors(int32 SectionIndex, const TArray<FColor>& VertexColors);
	void ClearMeshSection(int32 SectionIndex);
	void ClearAllMeshSections();
	void SetMeshSectionVisible(int32 SectionIndex, bool bNewVisibility);
	bool IsMeshSectionVisible(int32 SectionIndex) const;
	int32 GetNumSections() const { return ProcMeshSections.Num(); }
	// The section's data (the pointer is invalid after sections are added or removed).
	FProcMeshSection* GetProcMeshSection(int32 SectionIndex);
	void SetProcMeshSection(int32 SectionIndex, const FProcMeshSection& Section);

	// The map's pieces: drawn through cached draw commands (never updated; an update rebuilds the whole render state).
	void SetStaticDraw(bool bInStaticDraw);
	bool IsStaticDraw() const { return bStaticDraw; }

	//~ UPrimitiveComponent / UMeshComponent
	virtual FPrimitiveSceneProxy* CreateSceneProxy() override;
	virtual int32 GetNumMaterials() const override { return ProcMeshSections.Num(); }
	virtual FBoxSphereBounds CalcBounds(const FTransform& LocalToWorld) const override;

private:
	friend class FQLMeshSceneProxy;

	// exact bounds of all sections (a new or removed section)
	void SetExactBounds();
	// an update: new bounds only if the model grew out of the ones the renderer has
	void GrowBounds();

	TArray<FProcMeshSection> ProcMeshSections;
	FBox ShownBox = FBox(ForceInit);
	FBoxSphereBounds LocalBounds = FBoxSphereBounds(FVector::ZeroVector, FVector::ZeroVector, 0.0);
	bool bStaticDraw = false;
	bool bLoggedCountMismatch = false;
};
