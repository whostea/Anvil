#include "AnvilMeshActor.h"
#include "Components/DynamicMeshComponent.h"
#include "DynamicMesh/DynamicMeshAttributeSet.h"
#include "DynamicMesh/MeshNormals.h"
#include "Materials/MaterialInterface.h"
#include "Materials/Material.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "UObject/Package.h"
#include "PhysicsEngine/BodySetup.h"

#if WITH_EDITOR
#include "DynamicMeshToMeshDescription.h"
#include "MeshDescription.h"
#include "StaticMeshAttributes.h"
#include "StaticMeshCompiler.h"
#include "UObject/ObjectSaveContext.h"
#endif

using namespace UE::Geometry;

#if WITH_EDITOR
namespace AnvilMeshActorLocal
{
	/** Brushes whose static mesh is out of date. Only ever touched on the game thread. */
	TSet<TWeakObjectPtr<AAnvilMeshActor>>& OutOfDateBrushes()
	{
		static TSet<TWeakObjectPtr<AAnvilMeshActor>> Set;
		return Set;
	}
}
#endif

AAnvilMeshActor::AAnvilMeshActor(const FObjectInitializer& ObjectInitializer)
	: Super(ObjectInitializer)
{
	// The brush is a regular Static Mesh Actor: its static mesh component (created by AStaticMeshActor) is the root
	// and is what the level, the details panel, collision and the cooked game see. The editable source mesh hangs
	// under it as an editor-only helper that the component tree does not list and a cooked game does not load.
	DynamicMeshComponent = CreateDefaultSubobject<UDynamicMeshComponent>(TEXT("DynamicMeshComponent"));
	DynamicMeshComponent->SetupAttachment(GetRootComponent());
	DynamicMeshComponent->SetMobility(EComponentMobility::Static);
	DynamicMeshComponent->SetGenerateOverlapEvents(false);
	DynamicMeshComponent->SetCollisionProfileName(UCollisionProfile::BlockAll_ProfileName);
	DynamicMeshComponent->CollisionType = ECollisionTraceFlag::CTF_UseComplexAsSimple;
	DynamicMeshComponent->bEnableComplexCollision = true;
	DynamicMeshComponent->SetComplexAsSimpleCollisionEnabled(true, false);
	DynamicMeshComponent->SetCastShadow(true);
	DynamicMeshComponent->SetTangentsType(EDynamicMeshComponentTangentsMode::AutoCalculated);
#if WITH_EDITORONLY_DATA
	DynamicMeshComponent->SetIsVisualizationComponent(true);
#endif

	if (UStaticMeshComponent* StaticComp = GetStaticMeshComponent())
	{
		StaticComp->SetMobility(EComponentMobility::Static);
		StaticComp->SetCollisionProfileName(UCollisionProfile::BlockAll_ProfileName);
		// Hidden until the first static mesh build finishes; the dynamic mesh is on screen until then.
		StaticComp->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		StaticComp->SetVisibility(false);
		StaticComp->SetCastShadow(true);
	}
}

#if WITH_EDITOR
void AAnvilMeshActor::PostRegisterAllComponents()
{
	Super::PostRegisterAllComponents();

	// Brushes saved before the brush became a Static Mesh Actor still carry their old static mesh component.
	// The geometry lives in the editable mesh, so the old component simply goes and the new one is rebuilt.
	TInlineComponentArray<UStaticMeshComponent*> StaticComps(this);
	bool bRemovedLegacy = false;
	for (UStaticMeshComponent* Comp : StaticComps)
	{
		if (Comp && Comp != GetStaticMeshComponent() && Comp->GetName().StartsWith(TEXT("AnvilStaticMeshComponent")))
		{
			Comp->DestroyComponent();
			bRemovedLegacy = true;
		}
	}
	if (bRemovedLegacy)
	{
		if (DynamicMeshComponent && DynamicMeshComponent->GetAttachParent() != GetRootComponent())
		{
			DynamicMeshComponent->AttachToComponent(GetRootComponent(), FAttachmentTransformRules::KeepRelativeTransform);
		}
		MarkStaticMeshDirty();
	}
}
#endif

// =========================================================================
// Static mesh
// =========================================================================

void AAnvilMeshActor::ShowStaticMesh(bool bStatic)
{
	UDynamicMeshComponent* Dynamic = GetDynamicMeshComponent();
	if (!Dynamic || !GetStaticMeshComponent())
	{
		return;
	}

	const ECollisionEnabled::Type DynamicCollision = bStatic ? ECollisionEnabled::NoCollision : ECollisionEnabled::QueryAndPhysics;
	const ECollisionEnabled::Type StaticCollision = bStatic ? ECollisionEnabled::QueryAndPhysics : ECollisionEnabled::NoCollision;

	if (Dynamic->GetVisibleFlag() == bStatic)
	{
		Dynamic->SetVisibility(!bStatic);
	}
	if (Dynamic->GetCollisionEnabled() != DynamicCollision)
	{
		Dynamic->SetCollisionEnabled(DynamicCollision);
	}
	if (GetStaticMeshComponent()->GetVisibleFlag() != bStatic)
	{
		GetStaticMeshComponent()->SetVisibility(bStatic);
	}
	if (GetStaticMeshComponent()->GetCollisionEnabled() != StaticCollision)
	{
		GetStaticMeshComponent()->SetCollisionEnabled(StaticCollision);
	}
}

void AAnvilMeshActor::MarkStaticMeshDirty()
{
#if WITH_EDITOR
	if (IsTemplate() || StaticMeshState == EStaticMeshState::Dirty)
	{
		return;
	}
	StaticMeshState = EStaticMeshState::Dirty;
	AnvilMeshActorLocal::OutOfDateBrushes().Add(this);
#endif
	// Outside the editor nothing can rebuild the static mesh, so an edited brush simply stays dynamic.
	ShowStaticMesh(false);
}

#if WITH_EDITOR
bool AAnvilMeshActor::BeginStaticMeshBuild()
{
	const FDynamicMesh3* SourceMesh = GetAnvilMesh();
	UDynamicMeshComponent* Dynamic = GetDynamicMeshComponent();
	if (!SourceMesh || !Dynamic || !GetStaticMeshComponent() || SourceMesh->TriangleCount() == 0)
	{
		return false;
	}

	if (!GeneratedStaticMesh)
	{
		// Outer is the actor: the mesh is saved in the level with it and deleted with it.
		GeneratedStaticMesh = NewObject<UStaticMesh>(this, MakeUniqueObjectName(this, UStaticMesh::StaticClass(), TEXT("AnvilStaticMesh")));
	}
	UStaticMesh* StaticMesh = GeneratedStaticMesh;
	if (StaticMesh->IsCompiling())
	{
		FStaticMeshCompilingManager::Get().FinishCompilation({ StaticMesh });
	}

	FMeshDescription MeshDesc;
	FStaticMeshAttributes Attributes(MeshDesc);
	Attributes.Register();

	FDynamicMeshToMeshDescription Converter;
	Converter.Convert(SourceMesh, MeshDesc, false);

	// The converter creates one polygon group per material ID (polygon group N == material ID N), so there must be
	// at least as many slots as polygon groups, in the component's slot order.
	const int32 NumSlots = FMath::Max3(1, Dynamic->GetNumMaterials(), MeshDesc.PolygonGroups().GetArraySize());
	TArray<FStaticMaterial> StaticMaterials;
	StaticMaterials.Reserve(NumSlots);
	for (int32 Slot = 0; Slot < NumSlots; ++Slot)
	{
		UMaterialInterface* Material = Slot < Dynamic->GetNumMaterials() ? Dynamic->GetMaterial(Slot) : nullptr;
		if (!Material)
		{
			Material = UMaterial::GetDefaultMaterial(MD_Surface);
		}
		const FName SlotName(*FString::Printf(TEXT("MatSlot_%d"), Slot));
		StaticMaterials.Emplace(Material, SlotName, SlotName);
	}

	TPolygonGroupAttributesRef<FName> SlotNames = Attributes.GetPolygonGroupMaterialSlotNames();
	for (const FPolygonGroupID GroupID : MeshDesc.PolygonGroups().GetElementIDs())
	{
		SlotNames[GroupID] = StaticMaterials[FMath::Clamp(GroupID.GetValue(), 0, NumSlots - 1)].MaterialSlotName;
	}

	// Section -> material assignments cached by the previous build win over the slot names and go stale as soon
	// as the set of used material IDs changes.
	StaticMesh->GetSectionInfoMap().Clear();
	StaticMesh->GetOriginalSectionInfoMap().Clear();
	StaticMesh->SetStaticMaterials(StaticMaterials);

	StaticMesh->SetNumSourceModels(1);
	FMeshBuildSettings& BuildSettings = StaticMesh->GetSourceModel(0).BuildSettings;
	BuildSettings.bRecomputeNormals = false;   // the brush already carries the normals the user sees while editing
	BuildSettings.bRecomputeTangents = true;
	BuildSettings.bUseMikkTSpace = true;
	BuildSettings.bRemoveDegenerates = true;
	BuildSettings.bGenerateLightmapUVs = true;
	BuildSettings.SrcLightmapIndex = 0;
	BuildSettings.DstLightmapIndex = 1;
	BuildSettings.MinLightmapResolution = LightmapResolution;
	StaticMesh->SetLightMapCoordinateIndex(1);
	StaticMesh->SetLightMapResolution(LightmapResolution);

	StaticMesh->CreateMeshDescription(0, MoveTemp(MeshDesc));
	UStaticMesh::FCommitMeshDescriptionParams CommitParams;
	CommitParams.bMarkPackageDirty = false;
	// Identical brushes (copies, the same primitive spawned twice) share one derived-data entry.
	CommitParams.bUseHashAsGuid = true;
	StaticMesh->CommitMeshDescription(0, CommitParams);

	// Level geometry: collide against the render triangles, exactly like the dynamic mesh does while editing.
	StaticMesh->CreateBodySetup();
	if (UBodySetup* BodySetup = StaticMesh->GetBodySetup())
	{
		BodySetup->CollisionTraceFlag = CTF_UseComplexAsSimple;
	}

	StaticMesh->Build(true);
	return true;
}

void AAnvilMeshActor::FinishStaticMeshBuild()
{
	if (GeneratedStaticMesh && GeneratedStaticMesh->IsCompiling())
	{
		FStaticMeshCompilingManager::Get().FinishCompilation({ GeneratedStaticMesh.Get() });
	}
	if (GetStaticMeshComponent())
	{
		if (GetStaticMeshComponent()->GetStaticMesh() != GeneratedStaticMesh)
		{
			GetStaticMeshComponent()->SetStaticMesh(GeneratedStaticMesh);
		}
		// Materials always come from the generated mesh; a stray per-component override would hide later repaints.
		GetStaticMeshComponent()->EmptyOverrideMaterials();
	}
	StaticMeshState = EStaticMeshState::Clean;
	AnvilMeshActorLocal::OutOfDateBrushes().Remove(this);
	ShowStaticMesh(true);
}

void AAnvilMeshActor::FlushStaticMesh(bool bWaitForBuild)
{
	if (StaticMeshState == EStaticMeshState::Dirty)
	{
		if (BeginStaticMeshBuild())
		{
			StaticMeshState = EStaticMeshState::Building;
		}
		else
		{
			// Nothing to show (empty brush): keep the dynamic component, it renders nothing either.
			if (GetStaticMeshComponent() && GetStaticMeshComponent()->GetStaticMesh())
			{
				GetStaticMeshComponent()->SetStaticMesh(nullptr);
			}
			StaticMeshState = EStaticMeshState::Clean;
			AnvilMeshActorLocal::OutOfDateBrushes().Remove(this);
			return;
		}
	}
	if (StaticMeshState == EStaticMeshState::Building && (bWaitForBuild || !GeneratedStaticMesh || !GeneratedStaticMesh->IsCompiling()))
	{
		FinishStaticMeshBuild();
	}
}

void AAnvilMeshActor::TickStaticMeshBuilds(TFunctionRef<bool(const AAnvilMeshActor&)> IsHeld)
{
	// Starting a build converts the mesh on the game thread; spread a big batch (opening an old level) over a few ticks.
	int32 BuildsLeft = 24;

	const TArray<TWeakObjectPtr<AAnvilMeshActor>> Pending = AnvilMeshActorLocal::OutOfDateBrushes().Array();
	for (const TWeakObjectPtr<AAnvilMeshActor>& Weak : Pending)
	{
		AAnvilMeshActor* Actor = Weak.Get();
		const UWorld* World = Actor ? Actor->GetWorld() : nullptr;
		if (!IsValid(Actor) || !World || World->WorldType != EWorldType::Editor)
		{
			// Destroyed, or a copy living in a PIE / preview world: those keep whatever they show.
			AnvilMeshActorLocal::OutOfDateBrushes().Remove(Weak);
			continue;
		}

		if (Actor->StaticMeshState == EStaticMeshState::Dirty)
		{
			if (IsHeld(*Actor) || BuildsLeft <= 0)
			{
				continue;
			}
			--BuildsLeft;
		}
		Actor->FlushStaticMesh(false);
	}
}

void AAnvilMeshActor::FlushAllStaticMeshes(UWorld* World)
{
	const TArray<TWeakObjectPtr<AAnvilMeshActor>> Pending = AnvilMeshActorLocal::OutOfDateBrushes().Array();

	// Start everything first so the builds compile in parallel, then wait.
	for (const bool bWait : { false, true })
	{
		for (const TWeakObjectPtr<AAnvilMeshActor>& Weak : Pending)
		{
			AAnvilMeshActor* Actor = Weak.Get();
			if (IsValid(Actor) && (!World || Actor->GetWorld() == World))
			{
				Actor->FlushStaticMesh(bWait);
			}
		}
	}
}

void AAnvilMeshActor::PreSave(FObjectPreSaveContext ObjectSaveContext)
{
	// What goes to disk is always the finished static mesh, never a half-edited brush.
	if (!IsTemplate() && !ObjectSaveContext.IsCooking() && StaticMeshState != EStaticMeshState::Clean)
	{
		FlushStaticMesh(true);
	}
	Super::PreSave(ObjectSaveContext);
}

void AAnvilMeshActor::PostEditImport()
{
	Super::PostEditImport();
	// Pasted from text: the generated mesh does not travel through the clipboard.
	MarkTopologyDirty();
	MarkStaticMeshDirty();
}
#endif // WITH_EDITOR

const FDynamicMesh3* AAnvilMeshActor::GetAnvilMesh() const
{
	if (const UDynamicMeshComponent* Comp = GetDynamicMeshComponent())
	{
		return Comp->GetMesh();
	}
	return nullptr;
}

FDynamicMesh3* AAnvilMeshActor::GetAnvilMeshMutable()
{
	if (UDynamicMeshComponent* Comp = GetDynamicMeshComponent())
	{
		return Comp->GetMesh();
	}
	return nullptr;
}

void AAnvilMeshActor::EnsureMeshAttributes(FDynamicMesh3& Mesh)
{
	if (!Mesh.HasTriangleGroups())
	{
		Mesh.EnableTriangleGroups(0);
	}
	if (!Mesh.HasAttributes())
	{
		Mesh.EnableAttributes();
	}
	FDynamicMeshAttributeSet* Attribs = Mesh.Attributes();
	if (Attribs)
	{
		if (Attribs->NumUVLayers() < 1)
		{
			Attribs->SetNumUVLayers(1);
		}
		if (Attribs->NumNormalLayers() < 1)
		{
			Attribs->SetNumNormalLayers(1);
		}
		if (!Attribs->HasMaterialID())
		{
			Attribs->EnableMaterialID();
		}
	}
}

void AAnvilMeshActor::RecomputeMeshNormals(FDynamicMesh3& Mesh) const
{
	EnsureMeshAttributes(Mesh);
	FDynamicMeshNormalOverlay* NormalOverlay = Mesh.Attributes()->PrimaryNormals();
	if (!NormalOverlay)
	{
		return;
	}

	if (bSharpNormalsOnGroupBoundaries)
	{
		FMeshNormals::InitializeOverlayTopologyFromFaceGroups(&Mesh, NormalOverlay);
		FMeshNormals::QuickRecomputeOverlayNormals(Mesh, false, true, true, false);
	}
	else if (NormalSmoothingAngle <= 1.0f)
	{
		FMeshNormals::InitializeOverlayToPerTriangleNormals(NormalOverlay);
	}
	else
	{
		FMeshNormals::InitializeOverlayTopologyFromOpeningAngle(&Mesh, NormalOverlay, static_cast<double>(NormalSmoothingAngle));
		FMeshNormals::QuickRecomputeOverlayNormals(Mesh, false, true, true, false);
	}
}

void AAnvilMeshActor::CommitMeshEdit(bool bRecomputeNormals, bool bRebuildCollision)
{
	UDynamicMeshComponent* Comp = GetDynamicMeshComponent();
	if (!Comp)
	{
		return;
	}

	if (FDynamicMesh3* Mesh = Comp->GetMesh())
	{
		EnsureMeshAttributes(*Mesh);
		if (bRecomputeNormals)
		{
			RecomputeMeshNormals(*Mesh);
		}
	}

	MarkTopologyDirty();
	MarkStaticMeshDirty();
	Comp->NotifyMeshUpdated();
	Comp->MarkRenderStateDirty();

	if (bRebuildCollision && bAutoUpdateCollision)
	{
		Comp->UpdateCollision(false);
	}
}

void AAnvilMeshActor::EditAnvilMesh(TFunctionRef<void(FDynamicMesh3&)> EditFunc, bool bRecomputeNormals, bool bRebuildCollision)
{
	UDynamicMeshComponent* Comp = GetDynamicMeshComponent();
	if (!Comp)
	{
		return;
	}

	if (FDynamicMesh3* Mesh = Comp->GetMesh())
	{
		EnsureMeshAttributes(*Mesh);
		EditFunc(*Mesh);
		CommitMeshEdit(bRecomputeNormals, bRebuildCollision);
	}
}

void AAnvilMeshActor::SetAnvilMesh(FDynamicMesh3&& NewMesh, bool bRecomputeNormals)
{
	UDynamicMeshComponent* Comp = GetDynamicMeshComponent();
	if (!Comp)
	{
		return;
	}

	EnsureMeshAttributes(NewMesh);
	if (bRecomputeNormals)
	{
		RecomputeMeshNormals(NewMesh);
	}

	Comp->SetMesh(MoveTemp(NewMesh));
	MarkTopologyDirty();
	MarkStaticMeshDirty();

	if (bAutoUpdateCollision)
	{
		Comp->UpdateCollision(false);
	}
}

const FGroupTopology& AAnvilMeshActor::GetGroupTopology()
{
	const FDynamicMesh3* Mesh = GetAnvilMesh();
	if (!CachedTopology || bTopologyDirty || (Mesh && CachedTopology->GetMesh() != Mesh))
	{
		CachedTopology = MakeUnique<FGroupTopology>(Mesh, true);
		bTopologyDirty = false;
	}
	return *CachedTopology;
}

void AAnvilMeshActor::MarkTopologyDirty()
{
	bTopologyDirty = true;
}

int32 AAnvilMeshActor::EnsureMaterialSlot(UMaterialInterface* Material)
{
	UDynamicMeshComponent* Comp = GetDynamicMeshComponent();
	if (!Comp)
	{
		return 0;
	}

	if (!Material)
	{
		Material = UMaterial::GetDefaultMaterial(MD_Surface);
	}

	const int32 NumMats = Comp->GetNumMaterials();
	for (int32 Idx = 0; Idx < NumMats; ++Idx)
	{
		if (Comp->GetMaterial(Idx) == Material)
		{
			return Idx;
		}
	}

	const int32 NewSlot = NumMats;
	Comp->SetMaterial(NewSlot, Material);
	MarkStaticMeshDirty();
	return NewSlot;
}

UMaterialInterface* AAnvilMeshActor::GetMaterialForSlot(int32 MaterialID) const
{
	if (const UDynamicMeshComponent* Comp = GetDynamicMeshComponent())
	{
		if (MaterialID >= 0 && MaterialID < Comp->GetNumMaterials())
		{
			return Comp->GetMaterial(MaterialID);
		}
		if (Comp->GetNumMaterials() > 0)
		{
			return Comp->GetMaterial(0);
		}
	}
	return nullptr;
}

FAnvilMeshSnapshot AAnvilMeshActor::CaptureSnapshot() const
{
	FAnvilMeshSnapshot Snap;
	if (const FDynamicMesh3* Mesh = GetAnvilMesh())
	{
		Snap.Mesh.Copy(*Mesh, true, true, true, true);
	}
	if (const UDynamicMeshComponent* Comp = GetDynamicMeshComponent())
	{
		const int32 NumMats = Comp->GetNumMaterials();
		Snap.Materials.Reserve(NumMats);
		for (int32 i = 0; i < NumMats; ++i)
		{
			Snap.Materials.Add(Comp->GetMaterial(i));
		}
	}
	return Snap;
}

void AAnvilMeshActor::ApplySnapshot(const FAnvilMeshSnapshot& Snapshot, bool bRebuildCollision)
{
	UDynamicMeshComponent* Comp = GetDynamicMeshComponent();
	if (!Comp)
	{
		return;
	}

	FDynamicMesh3 MeshCopy;
	MeshCopy.Copy(Snapshot.Mesh, true, true, true, true);
	Comp->SetMesh(MoveTemp(MeshCopy));

	Comp->ConfigureMaterialSet(Snapshot.Materials);
	MarkTopologyDirty();
	MarkStaticMeshDirty();
	Comp->NotifyMeshUpdated();
	if (bRebuildCollision && bAutoUpdateCollision)
	{
		Comp->UpdateCollision(false);
	}
}

void AAnvilMeshActor::EnsureDefaultMaterial(UMaterialInterface* FallbackMaterial)
{
	UDynamicMeshComponent* Comp = GetDynamicMeshComponent();
	if (!Comp)
	{
		return;
	}

	if (Comp->GetNumMaterials() == 0 || Comp->GetMaterial(0) == nullptr)
	{
		Comp->SetMaterial(0, FallbackMaterial ? FallbackMaterial : UMaterial::GetDefaultMaterial(MD_Surface));
		MarkStaticMeshDirty();
	}
}

void AAnvilMeshActor::PostLoad()
{
	Super::PostLoad();
	MarkTopologyDirty();

#if WITH_EDITOR
	// Brushes saved before the static mesh existed (or whose mesh was lost) get one on the next background tick.
	const UDynamicMeshComponent* Dynamic = GetDynamicMeshComponent();
	const bool bHasGeometry = Dynamic && Dynamic->GetMesh() && Dynamic->GetMesh()->TriangleCount() > 0;
	const bool bHasStaticMesh = GeneratedStaticMesh && GetStaticMeshComponent() && GetStaticMeshComponent()->GetStaticMesh() == GeneratedStaticMesh;
	if (bHasGeometry && !bHasStaticMesh)
	{
		MarkStaticMeshDirty();
	}
#endif
}

void AAnvilMeshActor::PostDuplicate(bool bDuplicateForPIE)
{
	Super::PostDuplicate(bDuplicateForPIE);
	MarkTopologyDirty();

#if WITH_EDITOR
	// A copy made for a play session (including the per-cell containers World Partition generates) keeps the
	// duplicated static mesh as is: the engine builds duplicated static meshes itself and waits for them before
	// play starts. Building it here as well races that build and crashes in the render resources.
	const UPackage* Package = GetOutermost();
	const bool bForPlay = bDuplicateForPIE || GIsPlayInEditorWorld
		|| (Package && (Package->HasAnyPackageFlags(PKG_PlayInEditor) || Package->GetName().Contains(PLAYWORLD_PACKAGE_PREFIX)));
	if (!bForPlay)
	{
		// An editor copy (Ctrl+D, Alt+drag) gets a static mesh of its own.
		MarkStaticMeshDirty();
	}
#endif
}

#if WITH_EDITOR
void AAnvilMeshActor::PostEditUndo()
{
	Super::PostEditUndo();
	MarkTopologyDirty();
	MarkStaticMeshDirty();
	if (UDynamicMeshComponent* Comp = GetDynamicMeshComponent())
	{
		Comp->NotifyMeshUpdated();
		if (bAutoUpdateCollision)
		{
			Comp->UpdateCollision(false);
		}
	}
}

void AAnvilMeshActor::PostEditChangeProperty(FPropertyChangedEvent& PropertyChangedEvent)
{
	Super::PostEditChangeProperty(PropertyChangedEvent);
	const FName PropName = PropertyChangedEvent.GetPropertyName();
	if (PropName == GET_MEMBER_NAME_CHECKED(AAnvilMeshActor, NormalSmoothingAngle) ||
		PropName == GET_MEMBER_NAME_CHECKED(AAnvilMeshActor, bSharpNormalsOnGroupBoundaries))
	{
		CommitMeshEdit(true, false);
	}
	else if (PropName == GET_MEMBER_NAME_CHECKED(AAnvilMeshActor, LightmapResolution))
	{
		MarkStaticMeshDirty();
	}
}
#endif

FAnvilMeshSnapshotChange::FAnvilMeshSnapshotChange(FAnvilMeshSnapshot&& InBefore, FAnvilMeshSnapshot&& InAfter)
	: Before(MoveTemp(InBefore))
	, After(MoveTemp(InAfter))
{
}

void FAnvilMeshSnapshotChange::Apply(UObject* Object)
{
	if (AAnvilMeshActor* Actor = Cast<AAnvilMeshActor>(Object))
	{
		Actor->ApplySnapshot(After);
	}
}

void FAnvilMeshSnapshotChange::Revert(UObject* Object)
{
	if (AAnvilMeshActor* Actor = Cast<AAnvilMeshActor>(Object))
	{
		Actor->ApplySnapshot(Before);
	}
}
