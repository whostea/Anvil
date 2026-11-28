#pragma once

#include "CoreMinimal.h"
#include "Engine/StaticMeshActor.h"
#include "Components/DynamicMeshComponent.h"
#include "DynamicMesh/DynamicMesh3.h"
#include "GroupTopology.h"
#include "AnvilGroupTopology.h"
#include "Misc/Change.h"
#include "AnvilMeshActor.generated.h"

class UStaticMesh;
class UStaticMeshComponent;
class UMaterialInterface;

/**
 * Snapshot of an Anvil mesh + its material slot list for instant Undo/Redo.
 */
struct ANVILRUNTIME_API FAnvilMeshSnapshot
{
	UE::Geometry::FDynamicMesh3 Mesh;
	TArray<TObjectPtr<UMaterialInterface>> Materials;
};

/**
 * Editable polygroup level-geometry actor created and edited by Anvil Mode.
 *
 * The brush is a static mesh from the start, there is no bake step:
 *   - the DynamicMeshComponent holds the editable source (polygroups, UVs, normals, material IDs) and is what
 *     you see while the brush is being edited;
 *   - as soon as the brush is left alone, a UStaticMesh that lives inside the level together with the actor is
 *     (re)built from it in the background and the StaticMeshComponent takes over rendering and collision.
 * So in the saved level, in PIE and in a packaged game the brush is an ordinary static mesh (lightmap UVs,
 * distance field, Lumen cards), and duplicating a brush gives the copy its own mesh.
 */
UCLASS(Blueprintable, ClassGroup = "Anvil", meta = (DisplayName = "Static Mesh Actor (Anvil brush)"))
class ANVILRUNTIME_API AAnvilMeshActor : public AStaticMeshActor
{
	GENERATED_BODY()

public:
	AAnvilMeshActor(const FObjectInitializer& ObjectInitializer);

	/** Editable source of the brush (editor only: hidden from the component tree, not loaded by a cooked game). */
	UDynamicMeshComponent* GetDynamicMeshComponent() const { return DynamicMeshComponent; }

	/** Static mesh generated from the brush. Owned by this actor and saved inside the level. */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Anvil|Static Mesh", TextExportTransient)
	TObjectPtr<UStaticMesh> GeneratedStaticMesh;

	/** Lightmap resolution of the generated static mesh (lightmap UVs are generated automatically). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Anvil|Static Mesh", meta = (ClampMin = "4", ClampMax = "4096"))
	int32 LightmapResolution = 64;

	/** Angle threshold (degrees) for auto-computed sharp normals across group/triangle edges. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Anvil|Mesh", meta = (ClampMin = "0.0", ClampMax = "180.0"))
	float NormalSmoothingAngle = 35.0f;

	/** Keep sharp normals along PolyGroup boundaries (recommended for crisp architecture). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Anvil|Mesh")
	bool bSharpNormalsOnGroupBoundaries = true;

	/** Automatically rebuild complex collision after edits. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Anvil|Mesh")
	bool bAutoUpdateCollision = true;

	/** Read-only access to the underlying FDynamicMesh3. */
	const UE::Geometry::FDynamicMesh3* GetAnvilMesh() const;

	/** Mutable access to the underlying FDynamicMesh3 (prefer EditAnvilMesh for automatic rebuilds). */
	UE::Geometry::FDynamicMesh3* GetAnvilMeshMutable();

	/** Ensure the mesh has triangle groups, attribute set, primary UV, normal overlay, and material ID attribute. */
	static void EnsureMeshAttributes(UE::Geometry::FDynamicMesh3& Mesh);

	/** Recompute normals according to actor settings, rebuild topology cache, and refresh render/collision data. */
	void CommitMeshEdit(bool bRecomputeNormals = true, bool bRebuildCollision = true);

	/** Edit the mesh inside a lambda and automatically refresh normals, topology cache, rendering, and collision. */
	void EditAnvilMesh(TFunctionRef<void(UE::Geometry::FDynamicMesh3&)> EditFunc, bool bRecomputeNormals = true, bool bRebuildCollision = true);

	/** Replace the entire mesh and refresh everything. */
	void SetAnvilMesh(UE::Geometry::FDynamicMesh3&& NewMesh, bool bRecomputeNormals = true);

	/** Returns the cached FGroupTopology, rebuilding it automatically if dirty. */
	const UE::Geometry::FGroupTopology& GetGroupTopology();

	/** Force topology cache rebuild on next query. */
	void MarkTopologyDirty();

	/** Find or append a material slot on the DynamicMeshComponent and return its MaterialID. */
	int32 EnsureMaterialSlot(UMaterialInterface* Material);

	/** Get the material assigned to MaterialID (or nullptr). */
	UMaterialInterface* GetMaterialForSlot(int32 MaterialID) const;

	/** Capture a full mesh + material snapshot for undo/redo. */
	FAnvilMeshSnapshot CaptureSnapshot() const;

	/** Restore a previously captured snapshot. Pass bRebuildCollision=false for live previews that re-apply every mouse move. */
	void ApplySnapshot(const FAnvilMeshSnapshot& Snapshot, bool bRebuildCollision = true);

	/** Ensure there is at least one valid material assigned. */
	void EnsureDefaultMaterial(UMaterialInterface* FallbackMaterial);

	/**
	 * The source mesh or its materials changed: show the editable mesh and queue a static mesh rebuild.
	 * Called by every edit entry point of this class; cheap when the brush is already dirty.
	 */
	void MarkStaticMeshDirty();

	UStaticMeshComponent* GetAnvilStaticMeshComponent() const { return GetStaticMeshComponent(); }

	virtual void PostLoad() override;
	virtual void PostDuplicate(bool bDuplicateForPIE) override;
#if WITH_EDITOR
	/** True while the static mesh is out of date (or still compiling) and the editable mesh is on screen. */
	bool IsStaticMeshOutOfDate() const { return StaticMeshState != EStaticMeshState::Clean; }

	/** Rebuild the static mesh now if it is out of date. bWaitForBuild blocks until it is on screen (save, PIE). */
	void FlushStaticMesh(bool bWaitForBuild);

	/**
	 * Drive the background rebuilds; called a few times per second by the editor module.
	 * IsHeld returns true for a brush the user is in the middle of editing, which postpones its rebuild.
	 */
	static void TickStaticMeshBuilds(TFunctionRef<bool(const AAnvilMeshActor&)> IsHeld);

	/** Bring every out-of-date brush of World (all editor worlds when null) up to date, blocking. */
	static void FlushAllStaticMeshes(UWorld* World);

	virtual void PreSave(FObjectPreSaveContext ObjectSaveContext) override;
	virtual void PostRegisterAllComponents() override;
	virtual void PostEditImport() override;
	virtual void PostEditUndo() override;
	virtual void PostEditChangeProperty(FPropertyChangedEvent& PropertyChangedEvent) override;
#endif

private:
	UPROPERTY()
	TObjectPtr<UDynamicMeshComponent> DynamicMeshComponent;

	void RecomputeMeshNormals(UE::Geometry::FDynamicMesh3& Mesh) const;

	/** Choose which component renders and collides: the generated static mesh or the editable dynamic mesh. */
	void ShowStaticMesh(bool bStatic);

#if WITH_EDITOR
	enum class EStaticMeshState : uint8
	{
		Clean,     // static mesh matches the source and is on screen
		Dirty,     // source changed, rebuild pending
		Building   // rebuild started, waiting for the async static mesh compile
	};

	/** Convert the source mesh and start the static mesh build. Returns false when there is nothing to build. */
	bool BeginStaticMeshBuild();
	void FinishStaticMeshBuild();

	EStaticMeshState StaticMeshState = EStaticMeshState::Clean;
#endif

	TUniquePtr<UE::Geometry::FGroupTopology> CachedTopology;
	bool bTopologyDirty = true;
};

/**
 * Undo/Redo FCommandChange for AAnvilMeshActor edits.
 */
class ANVILRUNTIME_API FAnvilMeshSnapshotChange : public FCommandChange
{
public:
	FAnvilMeshSnapshotChange(FAnvilMeshSnapshot&& InBefore, FAnvilMeshSnapshot&& InAfter);

	virtual void Apply(UObject* Object) override;
	virtual void Revert(UObject* Object) override;
	virtual FString ToString() const override { return TEXT("Anvil Mesh Edit"); }

private:
	FAnvilMeshSnapshot Before;
	FAnvilMeshSnapshot After;
};
