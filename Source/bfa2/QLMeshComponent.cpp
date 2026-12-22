// Made from Epic's ProceduralMeshComponent (Engine/Plugins/Runtime/ProceduralMeshComponent, UE 5.8); see the header for
// what differs.

#include "QLMeshComponent.h"

#include "DynamicMeshBuilder.h"
#include "Engine/Engine.h"
#include "MaterialDomain.h"
#include "Materials/Material.h"
#include "Materials/MaterialRenderProxy.h"
#include "PrimitiveDrawingUtils.h"
#include "PrimitiveSceneProxy.h"
#include "PrimitiveUniformShaderParametersBuilder.h"
#include "PrimitiveViewRelevance.h"
#include "ProfilingDebugging/CpuProfilerTrace.h"
#include "QLCore.h"
#include "RayTracingInstance.h"
#include "RenderUtils.h"
#include "SceneInterface.h"
#include "SceneView.h"
#include "StaticMeshResources.h"

#include UE_INLINE_GENERATED_CPP_BY_NAME(QLMeshComponent)

namespace
{
	// one section on the render thread
	class FQLMeshProxySection
	{
	public:
		UMaterialInterface* Material = nullptr;
		FStaticMeshVertexBuffers VertexBuffers;
		FDynamicMeshIndexBuffer32 IndexBuffer;
		FLocalVertexFactory VertexFactory;
		bool bSectionVisible = true;
#if RHI_RAYTRACING
		FRayTracingGeometry RayTracingGeometry;
#endif
		explicit FQLMeshProxySection(ERHIFeatureLevel::Type InFeatureLevel)
			: VertexFactory(InFeatureLevel, "FQLMeshProxySection")
		{
		}
	};

	// what an update sends: only the filled arrays are written and uploaded
	struct FQLMeshSectionUpdate
	{
		int32 Section = 0;
		TArray<FVector3f> Positions;
		TArray<FPackedNormal> TangentX;
		TArray<FPackedNormal> TangentZ; // the normal, W = the tangent Y sign
		TArray<FColor> Colors;
		TArray<FVector2f> UV0;
	};

	void ToDynamicVertex(FDynamicMeshVertex& Vert, const FProcMeshVertex& ProcVert)
	{
		Vert.Position = static_cast<FVector3f>(ProcVert.Position);
		Vert.Color = ProcVert.Color;
		Vert.TextureCoordinate[0] = FVector2f(ProcVert.UV0);
		Vert.TextureCoordinate[1] = FVector2f(ProcVert.UV1);
		Vert.TextureCoordinate[2] = FVector2f(ProcVert.UV2);
		Vert.TextureCoordinate[3] = FVector2f(ProcVert.UV3);
		Vert.TangentX = ProcVert.Tangent.TangentX;
		Vert.TangentZ = ProcVert.Normal;
		Vert.TangentZ.Vector.W = ProcVert.Tangent.bFlipTangentY ? -127 : 127;
	}

	void Upload(FRHICommandListBase& RHICmdList, FRHIBuffer* Buffer, const void* Data, uint32 Size)
	{
		if (Buffer && Data && Size > 0)
		{
			void* Target = RHICmdList.LockBuffer(Buffer, 0, Size, RLM_WriteOnly);
			FMemory::Memcpy(Target, Data, Size);
			RHICmdList.UnlockBuffer(Buffer);
		}
	}
}

class FQLMeshSceneProxy final : public FPrimitiveSceneProxy
{
public:
	SIZE_T GetTypeHash() const override
	{
		static size_t UniquePointer;
		return reinterpret_cast<size_t>(&UniquePointer);
	}

	explicit FQLMeshSceneProxy(UQLMeshComponent* Component)
		: FPrimitiveSceneProxy(Component)
		, MaterialRelevance(Component->GetMaterialRelevance(GetScene().GetShaderPlatform()))
		, bStaticDraw(Component->bStaticDraw)
	{
		if (bStaticDraw)
		{
			// cached draw commands read the primitive from the GPU scene, like a static mesh
			EnableGPUSceneSupportFlags();
		}
		else
		{
			// no static elements: a moved part need not have its (nonexistent) cached draw commands rebuilt
			bStaticElementsAlwaysUseProxyPrimitiveUniformBuffer = true;
		}
		const int32 NumSections = Component->ProcMeshSections.Num();
		Sections.AddZeroed(NumSections);
		for (int32 SectionIdx = 0; SectionIdx < NumSections; ++SectionIdx)
		{
			const FProcMeshSection& SrcSection = Component->ProcMeshSections[SectionIdx];
			if (SrcSection.ProcIndexBuffer.Num() == 0 || SrcSection.ProcVertexBuffer.Num() == 0)
			{
				continue;
			}
			FQLMeshProxySection* NewSection = new FQLMeshProxySection(GetScene().GetFeatureLevel());
			const int32 NumVerts = SrcSection.ProcVertexBuffer.Num();
			TArray<FDynamicMeshVertex> Vertices;
			Vertices.SetNumUninitialized(NumVerts);
			for (int32 VertIdx = 0; VertIdx < NumVerts; ++VertIdx)
			{
				ToDynamicVertex(Vertices[VertIdx], SrcSection.ProcVertexBuffer[VertIdx]);
			}
			NewSection->IndexBuffer.Indices = SrcSection.ProcIndexBuffer;
			NewSection->VertexBuffers.InitFromDynamicVertex(&NewSection->VertexFactory, Vertices, 4);
			BeginInitResource(&NewSection->VertexBuffers.PositionVertexBuffer);
			BeginInitResource(&NewSection->VertexBuffers.StaticMeshVertexBuffer);
			BeginInitResource(&NewSection->VertexBuffers.ColorVertexBuffer);
			BeginInitResource(&NewSection->IndexBuffer);
			BeginInitResource(&NewSection->VertexFactory);
			NewSection->Material = Component->GetMaterial(SectionIdx);
			if (!NewSection->Material)
			{
				NewSection->Material = UMaterial::GetDefaultMaterial(MD_Surface);
			}
			NewSection->bSectionVisible = SrcSection.bSectionVisible;
			Sections[SectionIdx] = NewSection;
#if RHI_RAYTRACING
			if (IsRayTracingEnabled())
			{
				ENQUEUE_RENDER_COMMAND(InitQLMeshRayTracingGeometry)(
					[DebugName = Component->GetFName(), NewSection](FRHICommandListImmediate& RHICmdList)
					{
						InitRayTracing(RHICmdList, NewSection, DebugName);
					});
			}
#endif
		}
	}

	virtual ~FQLMeshSceneProxy()
	{
		for (FQLMeshProxySection* Section : Sections)
		{
			if (Section)
			{
				Section->VertexBuffers.PositionVertexBuffer.ReleaseResource();
				Section->VertexBuffers.StaticMeshVertexBuffer.ReleaseResource();
				Section->VertexBuffers.ColorVertexBuffer.ReleaseResource();
				Section->IndexBuffer.ReleaseResource();
				Section->VertexFactory.ReleaseResource();
#if RHI_RAYTRACING
				Section->RayTracingGeometry.ReleaseResource();
#endif
				delete Section;
			}
		}
	}

#if RHI_RAYTRACING
	static void InitRayTracing(FRHICommandListBase& RHICmdList, FQLMeshProxySection* Section, FName DebugName)
	{
		FRayTracingGeometryInitializer Initializer;
		Initializer.DebugName = DebugName;
		Initializer.IndexBuffer = Section->IndexBuffer.IndexBufferRHI;
		Initializer.TotalPrimitiveCount = Section->IndexBuffer.Indices.Num() / 3;
		Initializer.GeometryType = RTGT_Triangles;
		Initializer.bFastBuild = true;
		Initializer.bAllowUpdate = false;
		FRayTracingGeometrySegment Segment;
		Segment.VertexBuffer = Section->VertexBuffers.PositionVertexBuffer.VertexBufferRHI;
		Segment.MaxVertices = Section->VertexBuffers.PositionVertexBuffer.GetNumVertices();
		Segment.NumPrimitives = Initializer.TotalPrimitiveCount;
		Initializer.Segments.Add(Segment);
		Section->RayTracingGeometry.SetInitializer(Initializer);
		Section->RayTracingGeometry.InitResource(RHICmdList);
	}
#endif

	// new vertex data from the game thread: only the arrays that came are written and uploaded
	void UpdateSection_RenderThread(FRHICommandListBase& RHICmdList, FQLMeshSectionUpdate* Update)
	{
		TRACE_CPUPROFILER_EVENT_SCOPE(QLMeshUpdateRT);
		const TUniquePtr<FQLMeshSectionUpdate> Owned(Update);
		if (!Sections.IsValidIndex(Update->Section) || !Sections[Update->Section])
		{
			return;
		}
		FQLMeshProxySection* Section = Sections[Update->Section];
		FStaticMeshVertexBuffers& Buffers = Section->VertexBuffers;
		const int32 NumVerts = static_cast<int32>(Buffers.PositionVertexBuffer.GetNumVertices());
		if (Update->Positions.Num() == NumVerts)
		{
			for (int32 I = 0; I < NumVerts; ++I)
			{
				Buffers.PositionVertexBuffer.VertexPosition(I) = Update->Positions[I];
			}
			Upload(RHICmdList, Buffers.PositionVertexBuffer.VertexBufferRHI, Buffers.PositionVertexBuffer.GetVertexData(),
				Buffers.PositionVertexBuffer.GetNumVertices() * Buffers.PositionVertexBuffer.GetStride());
		}
		if (Update->TangentZ.Num() == NumVerts && Update->TangentX.Num() == NumVerts)
		{
			for (int32 I = 0; I < NumVerts; ++I)
			{
				// as the procedural mesh does it (FDynamicMeshVertex::GetTangentY)
				FDynamicMeshVertex Vertex;
				Vertex.TangentX = Update->TangentX[I];
				Vertex.TangentZ = Update->TangentZ[I];
				Buffers.StaticMeshVertexBuffer.SetVertexTangents(I, Vertex.TangentX.ToFVector3f(), Vertex.GetTangentY(), Vertex.TangentZ.ToFVector3f());
			}
			Upload(RHICmdList, Buffers.StaticMeshVertexBuffer.TangentsVertexBuffer.VertexBufferRHI, Buffers.StaticMeshVertexBuffer.GetTangentData(),
				Buffers.StaticMeshVertexBuffer.GetTangentSize());
		}
		if (Update->Colors.Num() == NumVerts)
		{
			for (int32 I = 0; I < NumVerts; ++I)
			{
				Buffers.ColorVertexBuffer.VertexColor(I) = Update->Colors[I];
			}
			Upload(RHICmdList, Buffers.ColorVertexBuffer.VertexBufferRHI, Buffers.ColorVertexBuffer.GetVertexData(),
				Buffers.ColorVertexBuffer.GetNumVertices() * Buffers.ColorVertexBuffer.GetStride());
		}
		if (Update->UV0.Num() == NumVerts)
		{
			for (int32 I = 0; I < NumVerts; ++I)
			{
				Buffers.StaticMeshVertexBuffer.SetVertexUV(I, 0, Update->UV0[I]);
			}
			Upload(RHICmdList, Buffers.StaticMeshVertexBuffer.TexCoordVertexBuffer.VertexBufferRHI, Buffers.StaticMeshVertexBuffer.GetTexCoordData(),
				Buffers.StaticMeshVertexBuffer.GetTexCoordSize());
		}
#if RHI_RAYTRACING
		if (Update->Positions.Num() == NumVerts && IsRayTracingEnabled())
		{
			Section->RayTracingGeometry.ReleaseResource();
			InitRayTracing(RHICmdList, Section, FName(TEXT("QLMesh")));
		}
#endif
	}

	void SetSectionVisibility_RenderThread(int32 SectionIndex, bool bNewVisibility)
	{
		if (Sections.IsValidIndex(SectionIndex) && Sections[SectionIndex])
		{
			Sections[SectionIndex]->bSectionVisible = bNewVisibility;
		}
	}

	// the map's pieces: entered once, the renderer caches their draw commands
	virtual void DrawStaticElements(FStaticPrimitiveDrawInterface* PDI) override
	{
		if (!bStaticDraw)
		{
			return;
		}
		for (int32 Index = 0; Index < Sections.Num(); ++Index)
		{
			const FQLMeshProxySection* Section = Sections[Index];
			if (!Section || !Section->bSectionVisible)
			{
				continue;
			}
			FMeshBatch Mesh;
			FMeshBatchElement& Element = Mesh.Elements[0];
			Element.IndexBuffer = &Section->IndexBuffer;
			Element.FirstIndex = 0;
			Element.NumPrimitives = Section->IndexBuffer.Indices.Num() / 3;
			Element.MinVertexIndex = 0;
			Element.MaxVertexIndex = Section->VertexBuffers.PositionVertexBuffer.GetNumVertices() - 1;
			Element.VertexFactoryUserData = Section->VertexFactory.GetUniformBuffer();
			Mesh.VertexFactory = &Section->VertexFactory;
			Mesh.MaterialRenderProxy = Section->Material->GetRenderProxy();
			Mesh.ReverseCulling = IsLocalToWorldDeterminantNegative();
			Mesh.Type = PT_TriangleList;
			Mesh.DepthPriorityGroup = SDPG_World;
			Mesh.bCanApplyViewModeOverrides = false;
			Mesh.CastShadow = CastsDynamicShadow();
			Mesh.LODIndex = 0;
			Mesh.SegmentIndex = static_cast<uint8>(FMath::Min(Index, 255));
			Mesh.MeshIdInPrimitive = static_cast<uint16>(Index);
			PDI->DrawMesh(Mesh, FLT_MAX);
		}
	}

	virtual void GetDynamicMeshElements(const TArray<const FSceneView*>& Views, const FSceneViewFamily& ViewFamily, uint32 VisibilityMap, FMeshElementCollector& Collector) const override
	{
		TRACE_CPUPROFILER_EVENT_SCOPE(QLMeshElements);
		if (bStaticDraw)
		{
			return;
		}
		const bool bWireframe = AllowDebugViewmodes() && ViewFamily.EngineShowFlags.Wireframe;
		FColoredMaterialRenderProxy* WireframeMaterialInstance = nullptr;
		if (bWireframe)
		{
			WireframeMaterialInstance = new FColoredMaterialRenderProxy(GEngine->WireframeMaterial ? GEngine->WireframeMaterial->GetRenderProxy() : nullptr,
				FLinearColor(0.f, 0.5f, 1.f));
			Collector.RegisterOneFrameMaterialProxy(WireframeMaterialInstance);
		}
		for (const FQLMeshProxySection* Section : Sections)
		{
			if (!Section || !Section->bSectionVisible)
			{
				continue;
			}
			FMaterialRenderProxy* MaterialProxy = bWireframe ? WireframeMaterialInstance : Section->Material->GetRenderProxy();
			for (int32 ViewIndex = 0; ViewIndex < Views.Num(); ++ViewIndex)
			{
				if (!(VisibilityMap & (1 << ViewIndex)))
				{
					continue;
				}
				FMeshBatch& Mesh = Collector.AllocateMesh();
				FMeshBatchElement& BatchElement = Mesh.Elements[0];
				BatchElement.IndexBuffer = &Section->IndexBuffer;
				Mesh.bWireframe = bWireframe;
				Mesh.VertexFactory = &Section->VertexFactory;
				Mesh.MaterialRenderProxy = MaterialProxy;
				FDynamicPrimitiveUniformBuffer& DynamicPrimitiveUniformBuffer = Collector.AllocateOneFrameResource<FDynamicPrimitiveUniformBuffer>();
				FPrimitiveUniformShaderParametersBuilder Builder;
				BuildUniformShaderParameters(Builder);
				DynamicPrimitiveUniformBuffer.Set(Collector.GetRHICommandList(), Builder);
				BatchElement.PrimitiveUniformBufferResource = &DynamicPrimitiveUniformBuffer.UniformBuffer;
				BatchElement.FirstIndex = 0;
				BatchElement.NumPrimitives = Section->IndexBuffer.Indices.Num() / 3;
				BatchElement.MinVertexIndex = 0;
				BatchElement.MaxVertexIndex = Section->VertexBuffers.PositionVertexBuffer.GetNumVertices() - 1;
				Mesh.ReverseCulling = IsLocalToWorldDeterminantNegative();
				Mesh.Type = PT_TriangleList;
				Mesh.DepthPriorityGroup = SDPG_World;
				Mesh.bCanApplyViewModeOverrides = false;
				Collector.AddMesh(ViewIndex, Mesh);
			}
		}
#if !(UE_BUILD_SHIPPING || UE_BUILD_TEST)
		for (int32 ViewIndex = 0; ViewIndex < Views.Num(); ++ViewIndex)
		{
			if (VisibilityMap & (1 << ViewIndex))
			{
				RenderBounds(Collector.GetPDI(ViewIndex), ViewFamily.EngineShowFlags, GetBounds(), IsSelected());
			}
		}
#endif
	}

	virtual FPrimitiveViewRelevance GetViewRelevance(const FSceneView* View) const override
	{
		FPrimitiveViewRelevance Result;
		Result.bDrawRelevance = IsShown(View);
		Result.bShadowRelevance = IsShadowCast(View);
		Result.bStaticRelevance = bStaticDraw;
		Result.bDynamicRelevance = !bStaticDraw;
		Result.bRenderInMainPass = ShouldRenderInMainPass();
		Result.bUsesLightingChannels = GetLightingChannelMask() != GetDefaultLightingChannelMask();
		Result.bRenderCustomDepth = ShouldRenderCustomDepth();
		Result.bTranslucentSelfShadow = bCastVolumetricTranslucentShadow;
		MaterialRelevance.SetPrimitiveViewRelevance(Result);
		Result.bVelocityRelevance = DrawsVelocity() && Result.bOpaque && Result.bRenderInMainPass;
		return Result;
	}

	virtual bool CanBeOccluded() const override
	{
		return !MaterialRelevance.bDisableDepthTest;
	}

	virtual uint32 GetMemoryFootprint() const override
	{
		return sizeof(*this) + GetAllocatedSize();
	}

#if RHI_RAYTRACING
	virtual bool IsRayTracingRelevant() const override { return true; }
	virtual bool HasRayTracingRepresentation() const override { return true; }

	virtual void GetDynamicRayTracingInstances(FRayTracingInstanceCollector& Collector) override final
	{
		TConstArrayView<const FSceneView*> Views = Collector.GetViews();
		const uint32 VisibilityMap = Collector.GetVisibilityMap();
		const int32 FirstActiveViewIndex = FMath::CountTrailingZeros(VisibilityMap);
		if (!Views.IsValidIndex(FirstActiveViewIndex))
		{
			return;
		}
		const FSceneView* FirstActiveView = Views[FirstActiveViewIndex];
		for (const FQLMeshProxySection* Section : Sections)
		{
			if (!Section || !Section->bSectionVisible || !Section->RayTracingGeometry.IsValid())
			{
				continue;
			}
			FRayTracingInstance RayTracingInstance;
			RayTracingInstance.Geometry = &Section->RayTracingGeometry;
			RayTracingInstance.InstanceTransforms.Add(GetLocalToWorld());
			FMeshBatch MeshBatch;
			MeshBatch.VertexFactory = &Section->VertexFactory;
			MeshBatch.SegmentIndex = 0;
			MeshBatch.MaterialRenderProxy = Section->Material->GetRenderProxy();
			MeshBatch.ReverseCulling = IsLocalToWorldDeterminantNegative();
			MeshBatch.Type = PT_TriangleList;
			MeshBatch.DepthPriorityGroup = SDPG_World;
			MeshBatch.bCanApplyViewModeOverrides = false;
			MeshBatch.CastRayTracedShadow = IsShadowCast(FirstActiveView);
			FMeshBatchElement& BatchElement = MeshBatch.Elements[0];
			BatchElement.IndexBuffer = &Section->IndexBuffer;
			FDynamicPrimitiveUniformBuffer& DynamicPrimitiveUniformBuffer = Collector.AllocateOneFrameResource<FDynamicPrimitiveUniformBuffer>();
			FPrimitiveUniformShaderParametersBuilder Builder;
			BuildUniformShaderParameters(Builder);
			DynamicPrimitiveUniformBuffer.Set(Collector.GetRHICommandList(), Builder);
			BatchElement.PrimitiveUniformBufferResource = &DynamicPrimitiveUniformBuffer.UniformBuffer;
			BatchElement.FirstIndex = 0;
			BatchElement.NumPrimitives = Section->IndexBuffer.Indices.Num() / 3;
			BatchElement.MinVertexIndex = 0;
			BatchElement.MaxVertexIndex = Section->VertexBuffers.PositionVertexBuffer.GetNumVertices() - 1;
			RayTracingInstance.Materials.Add(MeshBatch);
			for (int32 ViewIndex = 0; ViewIndex < Views.Num(); ++ViewIndex)
			{
				if (VisibilityMap & (1 << ViewIndex))
				{
					Collector.AddRayTracingInstance(ViewIndex, RayTracingInstance);
				}
			}
		}
	}
#endif

private:
	TArray<FQLMeshProxySection*> Sections;
	FMaterialRelevance MaterialRelevance;
	bool bStaticDraw = false;
};

// -------------------------------------------------------------------------------------------------

UQLMeshComponent::UQLMeshComponent(const FObjectInitializer& ObjectInitializer)
	: Super(ObjectInitializer)
{
	PrimaryComponentTick.bCanEverTick = false;
}

void UQLMeshComponent::CreateMeshSection(int32 SectionIndex, const TArray<FVector>& Vertices, const TArray<int32>& Triangles, const TArray<FVector>& Normals,
	const TArray<FVector2D>& UV0, const TArray<FVector2D>& UV1, const TArray<FVector2D>& UV2, const TArray<FVector2D>& UV3,
	const TArray<FColor>& VertexColors, const TArray<FProcMeshTangent>& Tangents, bool /*bCreateCollision*/)
{
	if (SectionIndex < 0)
	{
		return;
	}
	if (SectionIndex >= ProcMeshSections.Num())
	{
		ProcMeshSections.SetNum(SectionIndex + 1, EAllowShrinking::No);
	}
	FProcMeshSection& NewSection = ProcMeshSections[SectionIndex];
	NewSection.Reset();
	const int32 NumVerts = Vertices.Num();
	NewSection.ProcVertexBuffer.AddUninitialized(NumVerts);
	for (int32 VertIdx = 0; VertIdx < NumVerts; ++VertIdx)
	{
		FProcMeshVertex& Vertex = NewSection.ProcVertexBuffer[VertIdx];
		Vertex.Position = Vertices[VertIdx];
		Vertex.Normal = Normals.Num() == NumVerts ? Normals[VertIdx] : FVector(0.0, 0.0, 1.0);
		Vertex.UV0 = UV0.Num() == NumVerts ? UV0[VertIdx] : FVector2D::ZeroVector;
		Vertex.UV1 = UV1.Num() == NumVerts ? UV1[VertIdx] : FVector2D::ZeroVector;
		Vertex.UV2 = UV2.Num() == NumVerts ? UV2[VertIdx] : FVector2D::ZeroVector;
		Vertex.UV3 = UV3.Num() == NumVerts ? UV3[VertIdx] : FVector2D::ZeroVector;
		Vertex.Color = VertexColors.Num() == NumVerts ? VertexColors[VertIdx] : FColor(255, 255, 255);
		Vertex.Tangent = Tangents.Num() == NumVerts ? Tangents[VertIdx] : FProcMeshTangent();
		NewSection.SectionLocalBox += Vertex.Position;
	}
	// triangles with three different corners in range (the procedural mesh drops the others too)
	const int32 MaxIndex = NumVerts - 1;
	const int32 NumTriIndices = (Triangles.Num() / 3) * 3;
	NewSection.ProcIndexBuffer.Reserve(NumTriIndices);
	for (int32 Index = 0; Index < NumTriIndices; Index += 3)
	{
		const int32 A = FMath::Min(Triangles[Index], MaxIndex);
		const int32 B = FMath::Min(Triangles[Index + 1], MaxIndex);
		const int32 C = FMath::Min(Triangles[Index + 2], MaxIndex);
		if (A != B && A != C && B != C)
		{
			NewSection.ProcIndexBuffer.Append({ static_cast<uint32>(A), static_cast<uint32>(B), static_cast<uint32>(C) });
		}
	}
	SetExactBounds();
	MarkRenderStateDirty();
}

void UQLMeshComponent::UpdateMeshSection(int32 SectionIndex, const TArray<FVector>& Vertices, const TArray<FVector>& Normals, const TArray<FVector2D>& UV0,
	const TArray<FColor>& VertexColors, const TArray<FProcMeshTangent>& Tangents)
{
	TRACE_CPUPROFILER_EVENT_SCOPE(QLMeshUpdateGT);
	if (!ProcMeshSections.IsValidIndex(SectionIndex))
	{
		return;
	}
	FProcMeshSection& Section = ProcMeshSections[SectionIndex];
	const int32 NumVerts = Section.ProcVertexBuffer.Num();
	if (Vertices.Num() != NumVerts)
	{
		if (!bLoggedCountMismatch)
		{
			bLoggedCountMismatch = true;
			UE_LOG(LogQL, Warning, TEXT("QLMesh %s: update with %d vertices for a section of %d (recreate the section instead)"), *GetName(), Vertices.Num(), NumVerts);
		}
		return;
	}
	const bool bNormals = Normals.Num() == NumVerts;
	const bool bTangents = Tangents.Num() == NumVerts;
	const bool bUV0 = UV0.Num() == NumVerts;
	const bool bColors = VertexColors.Num() == NumVerts;
	FBox Box(ForceInit);
	for (int32 I = 0; I < NumVerts; ++I)
	{
		FProcMeshVertex& Vertex = Section.ProcVertexBuffer[I];
		Vertex.Position = Vertices[I];
		Box += Vertices[I];
		if (bNormals)
		{
			Vertex.Normal = Normals[I];
		}
		if (bTangents)
		{
			Vertex.Tangent = Tangents[I];
		}
		if (bUV0)
		{
			Vertex.UV0 = UV0[I];
		}
		if (bColors)
		{
			Vertex.Color = VertexColors[I];
		}
	}
	Section.SectionLocalBox = Box;
	if (bStaticDraw)
	{
		SetExactBounds();
		MarkRenderStateDirty();
		return;
	}
	if (SceneProxy && !IsRenderStateDirty())
	{
		FQLMeshSectionUpdate* Update = new FQLMeshSectionUpdate;
		Update->Section = SectionIndex;
		Update->Positions.SetNumUninitialized(NumVerts);
		for (int32 I = 0; I < NumVerts; ++I)
		{
			Update->Positions[I] = static_cast<FVector3f>(Vertices[I]);
		}
		if (bNormals || bTangents)
		{
			Update->TangentX.SetNumUninitialized(NumVerts);
			Update->TangentZ.SetNumUninitialized(NumVerts);
			for (int32 I = 0; I < NumVerts; ++I)
			{
				const FProcMeshVertex& Vertex = Section.ProcVertexBuffer[I];
				Update->TangentX[I] = FPackedNormal(FVector3f(Vertex.Tangent.TangentX));
				FPackedNormal Z(FVector3f(Vertex.Normal));
				Z.Vector.W = Vertex.Tangent.bFlipTangentY ? -127 : 127;
				Update->TangentZ[I] = Z;
			}
		}
		if (bColors)
		{
			Update->Colors = VertexColors;
		}
		if (bUV0)
		{
			Update->UV0.SetNumUninitialized(NumVerts);
			for (int32 I = 0; I < NumVerts; ++I)
			{
				Update->UV0[I] = FVector2f(UV0[I]);
			}
		}
		FQLMeshSceneProxy* Proxy = static_cast<FQLMeshSceneProxy*>(SceneProxy);
		ENQUEUE_RENDER_COMMAND(QLMeshSectionUpdate)([Proxy, Update](FRHICommandListImmediate& RHICmdList) { Proxy->UpdateSection_RenderThread(RHICmdList, Update); });
	}
	GrowBounds();
}

void UQLMeshComponent::UpdateMeshSectionColors(int32 SectionIndex, const TArray<FColor>& VertexColors)
{
	TRACE_CPUPROFILER_EVENT_SCOPE(QLMeshUpdateColorsGT);
	if (!ProcMeshSections.IsValidIndex(SectionIndex))
	{
		return;
	}
	FProcMeshSection& Section = ProcMeshSections[SectionIndex];
	const int32 NumVerts = Section.ProcVertexBuffer.Num();
	if (VertexColors.Num() != NumVerts)
	{
		return;
	}
	for (int32 I = 0; I < NumVerts; ++I)
	{
		Section.ProcVertexBuffer[I].Color = VertexColors[I];
	}
	if (bStaticDraw)
	{
		MarkRenderStateDirty();
		return;
	}
	if (SceneProxy && !IsRenderStateDirty())
	{
		FQLMeshSectionUpdate* Update = new FQLMeshSectionUpdate;
		Update->Section = SectionIndex;
		Update->Colors = VertexColors;
		FQLMeshSceneProxy* Proxy = static_cast<FQLMeshSceneProxy*>(SceneProxy);
		ENQUEUE_RENDER_COMMAND(QLMeshSectionColors)([Proxy, Update](FRHICommandListImmediate& RHICmdList) { Proxy->UpdateSection_RenderThread(RHICmdList, Update); });
	}
}

void UQLMeshComponent::ClearMeshSection(int32 SectionIndex)
{
	if (ProcMeshSections.IsValidIndex(SectionIndex))
	{
		ProcMeshSections[SectionIndex].Reset();
		SetExactBounds();
		MarkRenderStateDirty();
	}
}

void UQLMeshComponent::ClearAllMeshSections()
{
	ProcMeshSections.Empty();
	SetExactBounds();
	MarkRenderStateDirty();
}

void UQLMeshComponent::SetMeshSectionVisible(int32 SectionIndex, bool bNewVisibility)
{
	if (!ProcMeshSections.IsValidIndex(SectionIndex))
	{
		return;
	}
	ProcMeshSections[SectionIndex].bSectionVisible = bNewVisibility;
	if (bStaticDraw)
	{
		MarkRenderStateDirty(); // the cached draw commands are made from the visible sections
	}
	else if (SceneProxy && !IsRenderStateDirty())
	{
		FQLMeshSceneProxy* Proxy = static_cast<FQLMeshSceneProxy*>(SceneProxy);
		ENQUEUE_RENDER_COMMAND(QLMeshSectionVisibility)([Proxy, SectionIndex, bNewVisibility](FRHICommandListImmediate&)
		{
			Proxy->SetSectionVisibility_RenderThread(SectionIndex, bNewVisibility);
		});
	}
}

bool UQLMeshComponent::IsMeshSectionVisible(int32 SectionIndex) const
{
	return ProcMeshSections.IsValidIndex(SectionIndex) && ProcMeshSections[SectionIndex].bSectionVisible;
}

FProcMeshSection* UQLMeshComponent::GetProcMeshSection(int32 SectionIndex)
{
	return ProcMeshSections.IsValidIndex(SectionIndex) ? &ProcMeshSections[SectionIndex] : nullptr;
}

void UQLMeshComponent::SetProcMeshSection(int32 SectionIndex, const FProcMeshSection& Section)
{
	if (SectionIndex < 0)
	{
		return;
	}
	if (SectionIndex >= ProcMeshSections.Num())
	{
		ProcMeshSections.SetNum(SectionIndex + 1, EAllowShrinking::No);
	}
	ProcMeshSections[SectionIndex] = Section;
	SetExactBounds();
	MarkRenderStateDirty();
}

void UQLMeshComponent::SetStaticDraw(bool bInStaticDraw)
{
	if (bStaticDraw != bInStaticDraw)
	{
		bStaticDraw = bInStaticDraw;
		MarkRenderStateDirty();
	}
}

void UQLMeshComponent::SetExactBounds()
{
	FBox Box(ForceInit);
	for (const FProcMeshSection& Section : ProcMeshSections)
	{
		Box += Section.SectionLocalBox;
	}
	ShownBox = Box;
	LocalBounds = Box.IsValid ? FBoxSphereBounds(Box) : FBoxSphereBounds(FVector::ZeroVector, FVector::ZeroVector, 0.0);
	UpdateBounds();
	MarkRenderTransformDirty();
}

void UQLMeshComponent::GrowBounds()
{
	FBox Box(ForceInit);
	for (const FProcMeshSection& Section : ProcMeshSections)
	{
		Box += Section.SectionLocalBox;
	}
	if (!Box.IsValid || (ShownBox.IsValid && ShownBox.IsInsideOrOn(Box.Min) && ShownBox.IsInsideOrOn(Box.Max)))
	{
		return;
	}
	// grown by a quarter: an animated model soon has bounds that hold all its frames and stops sending new ones
	ShownBox = (ShownBox.IsValid ? ShownBox + Box : Box).ExpandBy(Box.GetExtent() * 0.25);
	LocalBounds = FBoxSphereBounds(ShownBox);
	UpdateBounds();
	MarkRenderTransformDirty();
}

FPrimitiveSceneProxy* UQLMeshComponent::CreateSceneProxy()
{
	TRACE_CPUPROFILER_EVENT_SCOPE(QLMeshCreateProxy);
	return new FQLMeshSceneProxy(this);
}

FBoxSphereBounds UQLMeshComponent::CalcBounds(const FTransform& LocalToWorld) const
{
	FBoxSphereBounds Ret(LocalBounds.TransformBy(LocalToWorld));
	Ret.BoxExtent *= BoundsScale;
	Ret.SphereRadius *= BoundsScale;
	return Ret;
}
